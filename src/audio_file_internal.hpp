/// @file audio_file_internal.hpp
/// Shared by the backends of audio_file.hpp; not installed.
#pragma once
#include <cstddef>
#include <cstdint>

namespace bw64 {
namespace audio {
namespace detail {

/// The file's little-endian packed bytes (width each, 2 to 4) as count left-justified samples.
inline void unpack(uint8_t const* bytes, std::size_t count, uint32_t width,
                   int32_t* samples) {
  for (std::size_t i = 0; i < count; ++i) {
    uint32_t value = 0;
    for (uint32_t k = 0; k < width; ++k) {
      value |= static_cast<uint32_t>(*bytes++) << (32 - 8 * width + 8 * k);
    }
    samples[i] = static_cast<int32_t>(value);
  }
}

}  // namespace detail
}  // namespace audio
}  // namespace bw64
