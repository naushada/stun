#include "wav.h"

#include <fstream>
#include <iterator>
#include <vector>

namespace sip::audio {

namespace {

void put_u16le(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void put_u32le(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void put_str(std::vector<uint8_t>& b, const char* s) {
    while (*s) b.push_back(static_cast<uint8_t>(*s++));
}

uint16_t get_u16le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t get_u32le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

bool write_wav(const std::string& path, const std::vector<int16_t>& samples) {
    const uint32_t data_size = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
    const uint32_t byte_rate =
        static_cast<uint32_t>(kSampleRate * kChannels * (kBitsPerSample / 8));
    const uint16_t block_align =
        static_cast<uint16_t>(kChannels * (kBitsPerSample / 8));

    std::vector<uint8_t> b;
    b.reserve(44 + samples.size() * 2);

    put_str(b, "RIFF");
    put_u32le(b, 36 + data_size);  // everything after the RIFF size field
    put_str(b, "WAVE");

    put_str(b, "fmt ");
    put_u32le(b, 16);  // PCM fmt chunk size
    put_u16le(b, 1);   // PCM format
    put_u16le(b, kChannels);
    put_u32le(b, kSampleRate);
    put_u32le(b, byte_rate);
    put_u16le(b, block_align);
    put_u16le(b, kBitsPerSample);

    put_str(b, "data");
    put_u32le(b, data_size);
    for (int16_t s : samples) {
        b.push_back(static_cast<uint8_t>(s & 0xFF));
        b.push_back(static_cast<uint8_t>((s >> 8) & 0xFF));
    }

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(b.data()),
              static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(out);
}

bool read_wav(const std::string& path, std::vector<int16_t>& samples) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    if (b.size() < 44) return false;

    auto chunk_id = [&](std::size_t p) {
        return std::string(reinterpret_cast<const char*>(&b[p]), 4);
    };

    if (chunk_id(0) != "RIFF" || chunk_id(8) != "WAVE") return false;

    int channels = 0;
    int bits = 0;
    int rate = 0;
    bool have_fmt = false;
    const uint8_t* data = nullptr;
    uint32_t data_size = 0;

    std::size_t pos = 12;
    while (pos + 8 <= b.size()) {
        std::string id = chunk_id(pos);
        uint32_t size = get_u32le(&b[pos + 4]);
        // Never trust the declared chunk size: reject chunks that run past EOF.
        if (size > b.size() - pos - 8) break;
        const uint8_t* payload = &b[pos + 8];
        if (id == "fmt ") {
            if (size < 16) return false;
            channels = get_u16le(payload + 2);
            rate = static_cast<int>(get_u32le(payload + 4));
            bits = get_u16le(payload + 14);
            have_fmt = true;
        } else if (id == "data") {
            data = payload;
            data_size = size;
        }
        pos += 8 + size + (size & 1u);  // chunks are word-aligned
    }

    if (!have_fmt || !data) return false;
    if (channels != kChannels || bits != kBitsPerSample || rate != kSampleRate)
        return false;

    const std::size_t n = data_size / sizeof(int16_t);
    samples.resize(n);
    for (std::size_t i = 0; i < n; ++i)
        samples[i] = static_cast<int16_t>(get_u16le(&data[i * 2]));
    return true;
}

}  // namespace sip::audio
