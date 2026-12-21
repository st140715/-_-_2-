#include "wavebench/snapshot.hpp"

#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <limits>

#include "wavebench/wavebench.hpp"

namespace wavebench::detail {

namespace {

// Вычисление стандартной контрольной суммы CRC32 (полином IEEE 802.3: 0xEDB88320).
// Вычисляется по всем байтам заголовка и массива данных перед записью в хвост файла (§3.4).
std::uint32_t compute_crc32(const std::uint8_t* data, std::size_t size) noexcept {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint32_t>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

// Явная упаковка беззнаковых целых и double в little-endian (§3.4),
// чтобы формат файла не зависел от выравнивания структур компилятором (padding).
void append_u32_le(std::vector<std::uint8_t>& buf, std::uint32_t val) {
    buf.push_back(static_cast<std::uint8_t>(val & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((val >> 8) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((val >> 16) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((val >> 24) & 0xFFu));
}

void append_u64_le(std::vector<std::uint8_t>& buf, std::uint64_t val) {
    for (int shift = 0; shift < 64; shift += 8) {
        buf.push_back(static_cast<std::uint8_t>((val >> shift) & 0xFFu));
    }
}

void append_f64_le(std::vector<std::uint8_t>& buf, double val) {
    const auto bits = std::bit_cast<std::uint64_t>(val);
    append_u64_le(buf, bits);
}

std::uint32_t read_u32_le(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t read_u64_le(const std::uint8_t* p) noexcept {
    std::uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val |= static_cast<std::uint64_t>(p[i]) << (i * 8);
    }
    return val;
}

double read_f64_le(const std::uint8_t* p) noexcept {
    return std::bit_cast<double>(read_u64_le(p));
}

constexpr std::array<std::uint8_t, 4> kMagic = {'W', 'B', 'C', 'H'};
constexpr std::uint32_t kFormatVersion = 1;
constexpr std::size_t kHeaderSize = 24; // 4 (magic) + 4 (ver) + 4 (w) + 4 (h) + 8 (step)
constexpr std::size_t kCrcSize = 4;

} // namespace

void write_snapshot(
    const std::filesystem::path& file,
    std::size_t gw,
    std::size_t gh,
    std::size_t step,
    const std::vector<double>& field) {

    if (gw > std::numeric_limits<std::uint32_t>::max() ||
        gh > std::numeric_limits<std::uint32_t>::max()) {
        throw error("Grid dimensions exceed uint32_t limit for WBCH snapshot format");
    }

    if (field.size() != gw * gh) {
        throw error("Field size mismatch when writing WBCH snapshot");
    }

    // Собираем весь буфер в памяти, чтобы вычислить CRC32 за один проход и выполнить
    // единую атомарную системную операцию записи (минимизация времени I/O на барьере).
    const std::size_t payload_bytes = field.size() * sizeof(double);
    std::vector<std::uint8_t> buffer;
    buffer.reserve(kHeaderSize + payload_bytes + kCrcSize);

    // 1. Заголовок (24 байта)
    buffer.insert(buffer.end(), kMagic.begin(), kMagic.end());
    append_u32_le(buffer, kFormatVersion);
    append_u32_le(buffer, static_cast<std::uint32_t>(gw));
    append_u32_le(buffer, static_cast<std::uint32_t>(gh));
    append_u64_le(buffer, static_cast<std::uint64_t>(step));

    // 2. Полезная нагрузка: массив double построчно
    for (double val : field) {
        append_f64_le(buffer, val);
    }

    // 3. Хвост: CRC32 по всем предыдущим байтам (заголовок + данные)
    const std::uint32_t crc = compute_crc32(buffer.data(), buffer.size());
    append_u32_le(buffer, crc);

    // Открываем бинарный поток и записываем буфер на диск
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        throw error("Failed to open snapshot file for writing: " + file.string());
    }

    out.write(reinterpret_cast<const char*>(buffer.data()),
              static_cast<std::streamsize>(buffer.size()));
    out.flush();
    if (!out.good()) {
        throw error("I/O error while writing snapshot file: " + file.string());
    }
}

snapshot_data read_snapshot(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        throw error("Failed to open snapshot file for reading: " + file.string());
    }

    const std::streamsize file_size = in.tellg();
    if (file_size < static_cast<std::streamsize>(kHeaderSize + kCrcSize)) {
        throw error("Snapshot file is too small to contain WBCH header and CRC32");
    }

    std::vector<std::uint8_t> buffer(static_cast<std::size_t>(file_size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(buffer.data()), file_size);
    if (!in.good()) {
        throw error("I/O error while reading snapshot file: " + file.string());
    }

    // 1. Проверка магических байтов "WBCH"
    if (buffer[0] != kMagic[0] || buffer[1] != kMagic[1] ||
        buffer[2] != kMagic[2] || buffer[3] != kMagic[3]) {
        throw error("Invalid WBCH magic header");
    }

    // 2. Проверка версии формата
    const std::uint32_t version = read_u32_le(buffer.data() + 4);
    if (version != kFormatVersion) {
        throw error("Unsupported WBCH format version: " + std::to_string(version));
    }

    // 3. Проверка контрольной суммы CRC32 до разбора данных
    const std::size_t signed_len = buffer.size() - kCrcSize;
    const std::uint32_t expected_crc = read_u32_le(buffer.data() + signed_len);
    const std::uint32_t actual_crc = compute_crc32(buffer.data(), signed_len);
    if (expected_crc != actual_crc) {
        throw error("WBCH snapshot CRC32 mismatch (file is corrupted)");
    }

    // 4. Разбор метаданных и проверка соответствия фактического размера файла
    snapshot_data result;
    result.version = version;
    result.grid_w = read_u32_le(buffer.data() + 8);
    result.grid_h = read_u32_le(buffer.data() + 12);
    result.step = read_u64_le(buffer.data() + 16);

    const std::size_t expected_nodes =
        static_cast<std::size_t>(result.grid_w) * static_cast<std::size_t>(result.grid_h);
    const std::size_t expected_total_size =
        kHeaderSize + expected_nodes * sizeof(double) + kCrcSize;

    if (buffer.size() != expected_total_size) {
        throw error("WBCH snapshot file size does not match grid dimensions");
    }

    result.field.resize(expected_nodes);
    const std::uint8_t* payload_ptr = buffer.data() + kHeaderSize;
    for (std::size_t idx = 0; idx < expected_nodes; ++idx) {
        result.field[idx] = read_f64_le(payload_ptr + idx * sizeof(double));
    }

    return result;
}

} // namespace wavebench::detail