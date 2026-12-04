#include "audio_device.h"
#include "g711.h"
#include "tone_check.h"
#include "wav.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

void test_known_vectors() {
    CHECK(sip::audio::ulaw_to_linear(0xFF) == 0);      // +0
    CHECK(sip::audio::ulaw_to_linear(0x7F) == 0);      // -0
    CHECK(sip::audio::ulaw_to_linear(0x00) == -32124); // negative max
    CHECK(sip::audio::ulaw_to_linear(0x80) == 32124);  // positive max

    CHECK(sip::audio::linear_to_ulaw(0) == 0xFF);
    CHECK(sip::audio::linear_to_ulaw(-32124) == 0x00);
    CHECK(sip::audio::linear_to_ulaw(32124) == 0x80);
}

void test_roundtrip() {
    // μ-law is ~14-bit logarithmic: decode(encode(x)) stays within half a step
    // of x (≤ 512 in the top segment).
    for (int x = -32000; x <= 32000; x += 13) {
        int16_t in = static_cast<int16_t>(x);
        int16_t out = sip::audio::ulaw_to_linear(sip::audio::linear_to_ulaw(in));
        int err = out - in;
        if (err < 0) err = -err;
        CHECK(err <= 512);
    }
}

void test_bulk() {
    const int16_t in[4] = {0, 32124, -32124, 1000};
    uint8_t ulaw[4] = {};
    sip::audio::linear_to_ulaw(in, ulaw, 4);
    int16_t out[4] = {};
    sip::audio::ulaw_to_linear(ulaw, out, 4);
    for (int i = 0; i < 4; ++i) {
        int err = out[i] - in[i];
        if (err < 0) err = -err;
        CHECK(err <= 512);
    }
}

void test_wav_roundtrip() {
    const std::string path = "/tmp/sip_audio_test.wav";
    std::vector<int16_t> in;
    for (int i = 0; i < 1600; ++i)
        in.push_back(static_cast<int16_t>((i * 37) % 65536 - 32768));

    CHECK(sip::audio::write_wav(path, in));

    std::vector<int16_t> out;
    CHECK(sip::audio::read_wav(path, out));
    CHECK(out.size() == in.size());
    if (out.size() == in.size()) {
        for (std::size_t i = 0; i < in.size(); ++i) CHECK(out[i] == in[i]);
    }
}

void test_wav_rejects_truncated() {
    const std::string path = "/tmp/sip_audio_test_truncated.wav";
    std::vector<int16_t> samples(1600, 1234);
    CHECK(sip::audio::write_wav(path, samples));

    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    in.close();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size() / 2));
    out.close();

    // A data chunk that runs past EOF must be rejected, not read out of bounds.
    std::vector<int16_t> decoded;
    CHECK(!sip::audio::read_wav(path, decoded));
}

void test_sine_pipeline() {
    // Simulate capture -> u-law encode -> decode -> playback with a 440 Hz tone.
    constexpr int n = 8000;
    std::vector<int16_t> pcm(n);
    for (int i = 0; i < n; ++i)
        pcm[i] = static_cast<int16_t>(16000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * i / 8000.0));

    std::vector<uint8_t> ulaw(n);
    sip::audio::linear_to_ulaw(pcm.data(), ulaw.data(), n);

    std::vector<int16_t> decoded(n);
    sip::audio::ulaw_to_linear(ulaw.data(), decoded.data(), n);

    for (int i = 0; i < n; ++i) {
        int err = decoded[i] - pcm[i];
        if (err < 0) err = -err;
        CHECK(err <= 512);
    }
}

// Exercise the audio-device code path with miniaudio's null backend, which
// needs no hardware: capture returns silence and playback discards samples.
void test_null_device() {
    sip::audio::AudioCapture cap("null");
    CHECK(cap.valid());
    int16_t buf[160];
    CHECK(cap.read(buf, 160) == 160);

    sip::audio::AudioPlayback play("null");
    CHECK(play.valid());
    CHECK(play.write(buf, 160) == 160);
}

}  // namespace

// The "tone" microphone: a steady 440 Hz sine, delivered in real time.
void test_tone_capture() {
    sip::audio::AudioCapture capture("tone");
    CHECK(capture.valid());
    std::vector<int16_t> got(4000);  // 0.5 s
    CHECK(capture.read(got.data(), got.size()) == got.size());
    CHECK(sip::audio::test::tone_ratio(got, 0, got.size()) > 0.98);
}

// The "wav:<path>" speaker records what is played to it, written on close.
void test_wav_playback_records() {
    const std::string path = "/tmp/playback_record_test.wav";
    std::remove(path.c_str());
    std::vector<int16_t> in(1600);
    for (std::size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(i * 7);
    {
        sip::audio::AudioPlayback playback("wav:" + path);
        CHECK(playback.valid());
        CHECK(playback.try_write(in.data(), 800) == 800);
        CHECK(playback.try_write(in.data() + 800, 800) == 800);
    }
    std::vector<int16_t> out;
    CHECK(sip::audio::read_wav(path, out));
    CHECK(out == in);
}

// Asking for real hardware where there is none must fail, not quietly use
// miniaudio's null backend and "play" silence.
void test_real_device_without_hardware_fails() {
#ifdef __APPLE__
    std::printf("no-hardware test skipped: macOS has audio devices\n");
#else
    if (std::ifstream("/proc/asound/cards").good() && std::ifstream("/dev/snd/timer").good()) {
        std::printf("no-hardware test skipped: this machine has /dev/snd\n");
        return;
    }
    sip::audio::AudioCapture capture("default");
    sip::audio::AudioPlayback playback("default");
    CHECK(!capture.valid());
    CHECK(!playback.valid());
#endif
}

int main() {
    test_known_vectors();
    test_roundtrip();
    test_bulk();
    test_wav_roundtrip();
    test_wav_rejects_truncated();
    test_sine_pipeline();
    test_null_device();
    test_tone_capture();
    test_wav_playback_records();
    test_real_device_without_hardware_fails();

    if (failures == 0) {
        std::printf("All audio tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", failures);
    return 1;
}
