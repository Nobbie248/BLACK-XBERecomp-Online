// Exercise the real squadmate mix callback without opening an audio device.
#include "sound/peer.h"
#include "xdk/dsound.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>

static dsound::MixHook mix;
void dsound::SetMixHook(MixHook hook, bool effects) {
    assert(!effects);
    mix = hook;
}

int main() {
    sound::InstallPeerMixer();
    assert(mix);
    constexpr unsigned stride = dsound::kMixBins;
    std::array<float, stride * 193> bins{};
    uint8_t adpcm[36] = {0, 64}; // 64 samples at half scale, then the interpolation guard
    assert(sound::DecodePeerClip(adpcm, 35).empty());
    const auto clip = sound::DecodePeerClip(adpcm, sizeof adpcm);
    assert(clip.size() == 65 && clip.back() == 0);
    // With the camera looking along +Z, screen right is -X.
    const float listener[3]{}, front[]{0.f, 0.f, 1.f};
    const float right[]{-10.f, 0.f, 0.f}, left[]{10.f, 0.f, 0.f};
    bins.fill(.1f);
    mix(bins.data(), 1);
    assert(bins[0] == .1f);
    sound::PeerFire(clip, front, listener, front);
    mix(bins.data(), 47);
    mix(bins.data() + stride * 47, 146);
    for (unsigned i = 0; i < 190; ++i) {
        assert(std::abs(bins[i * stride] - .425f) < .0001f);
        assert(bins[i * stride] == bins[i * stride + 1]);
        assert(bins[i * stride + 2] == .1f);
    }
    assert(bins[191 * stride] > .1f && bins[192 * stride] == .1f);
    bins.fill(0);
    sound::PeerFire(clip, right, listener, front);
    mix(bins.data(), 193);
    assert(bins[0] == 0 && std::abs(bins[1] - .1625f * std::sqrt(2.f)) < .0001f);
    bins.fill(0);
    sound::PeerFire(clip, left, listener, front);
    mix(bins.data(), 1);
    assert(bins[1] == 0 && std::abs(bins[0] - .1625f * std::sqrt(2.f)) < .0001f);
    std::puts("PASS squadmate gunfire decoding, timing, falloff and stereo mix");
}
