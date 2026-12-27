#pragma once
#include <cstdint>
#include <vector>

namespace sound {
using PeerClip = std::vector<float>;
PeerClip DecodePeerClip(const uint8_t* bytes, uint32_t size);
void InstallPeerMixer();
void UpdatePeerListener(const float* listener, const float* aim);
// Clips are owned by the game's permanent gun bank cache.
void PeerFire(const PeerClip& clip, const float* position, const float* listener, const float* aim);
}
