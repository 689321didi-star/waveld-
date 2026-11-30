#include "experiment_config.hpp"

#include <fstream>
#include <iomanip>
#include <sstream>

namespace wave3d::tri_experiment {
namespace {

// FIPS 180-4 SHA-256 compression. Hash file bytes in chunks independent of
// host byte order, including files larger than the available model memory.
void compress(std::array<std::uint32_t, 8>& state, const unsigned char* block) {
    constexpr std::uint32_t constants[]{
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    const auto rotate = [](std::uint32_t value, int bits) {
        return (value >> bits) | (value << (32 - bits));
    };
    std::uint32_t words[64];
    for (int i = 0; i < 16; ++i) {
        const auto* bytes = block + 4 * i;
        words[i] = (std::uint32_t(bytes[0]) << 24) | (std::uint32_t(bytes[1]) << 16) |
                   (std::uint32_t(bytes[2]) << 8) | bytes[3];
    }
    for (int i = 16; i < 64; ++i) {
        const auto x = words[i - 15], y = words[i - 2];
        words[i] = words[i - 16] + (rotate(x, 7) ^ rotate(x, 18) ^ (x >> 3)) +
                   words[i - 7] + (rotate(y, 17) ^ rotate(y, 19) ^ (y >> 10));
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (int i = 0; i < 64; ++i) {
        const auto t1 = h + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) +
                        ((e & f) ^ (~e & g)) + constants[i] + words[i];
        const auto t2 = (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    const std::uint32_t rounds[]{a, b, c, d, e, f, g, h};
    for (int i = 0; i < 8; ++i) state[i] += rounds[i];
}

} // namespace

std::string file_sha256(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot hash file " + path.u8string());
    std::array<std::uint32_t, 8> digest{
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<unsigned char, 65536> buffer{};
    std::uint64_t size = 0;
    for (;;) {
        input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
        if (input.bad() || (!input && !input.eof()))
            throw std::runtime_error("Cannot finish hashing " + path.u8string());
        const auto count = static_cast<std::size_t>(input.gcount());
        size += count;
        const auto full = count - count % 64;
        for (std::size_t i = 0; i < full; i += 64) compress(digest, buffer.data() + i);
        if (!input.eof()) continue;
        const auto remaining = count - full;
        std::array<unsigned char, 128> final{};
        std::copy_n(buffer.data() + full, remaining, final.data());
        final[remaining] = 0x80;
        const auto end = remaining < 56 ? 64 : 128;
        for (int i = 0; i < 8; ++i) final[end - 1 - i] = static_cast<unsigned char>((size * 8) >> (i * 8));
        compress(digest, final.data());
        if (end == 128) compress(digest, final.data() + 64);
        break;
    }
    std::ostringstream result;
    result << std::hex << std::setfill('0');
    for (const auto word : digest) result << std::setw(8) << word;
    return result.str();
}

std::string json_string(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (const unsigned char character : value) {
        if (character == '"' || character == '\\') result += '\\';
        if (character < 32) {
            result += "\\u00";
            result += hex[character >> 4];
            result += hex[character & 15];
        } else result += static_cast<char>(character);
    }
    return result + '"';
}

std::ofstream output_file(const std::filesystem::path& path) {
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(path, std::ios::binary);
    output.imbue(std::locale::classic());
    output << std::setprecision(17);
    return output;
}

void write_record_origin(const FileInput& record, const FileInput& forward) {
    auto file = record.path;
    file += ".source";
    auto out = output_file(file);
    out << "Wave3DTriRecordSource 1\n" << record.sha256 << '\n' << forward.sha256 << ' '
        << std::quoted(forward.path.u8string()) << '\n';
    out.close();
}

} // namespace wave3d::tri_experiment
