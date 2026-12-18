// The part of the audio file layer that does not depend on the backend
// (audio_file_audiotoolbox.cpp or audio_file_libbw64.cpp, chosen by the CMake
// option BW64_AUDIO_BACKEND): the chunk ids, the format checks of the writer
// and the sequential and by-range reads, which sit on the backend's read.

#include "bw64/audio_file.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace bw64 {
  namespace audio {

    uint32_t chunkId(char const (&id)[5]) {
      return (static_cast<uint32_t>(static_cast<uint8_t>(id[0])) << 24) |
             (static_cast<uint32_t>(static_cast<uint8_t>(id[1])) << 16) |
             (static_cast<uint32_t>(static_cast<uint8_t>(id[2])) << 8) |
             static_cast<uint32_t>(static_cast<uint8_t>(id[3]));
    }

    bool Writer::checkFormat(std::string const& path, uint32_t channels,
                             uint32_t sampleRate, uint32_t bitDepth,
                             std::string& error) {
      bool const depthOk = bitDepth == 16 || bitDepth == 24 || bitDepth == 32;
      // The fmt chunk holds the channel count in 16 bits, the block alignment
      // in 16 and the byte rate in 32.
      bool const carried =
          depthOk && channels <= 65535 &&
          static_cast<uint64_t>(channels) * (bitDepth / 8) <= 65535 &&
          static_cast<uint64_t>(sampleRate) * channels * (bitDepth / 8) <=
              std::numeric_limits<uint32_t>::max();
      if (channels == 0 || sampleRate == 0 || !carried) {
        error = path + ": " + std::to_string(channels) + " channels at " +
                std::to_string(sampleRate) + " Hz and " +
                std::to_string(bitDepth) +
                " bits are not a PCM format this writer writes";
        return false;
      }
      return true;
    }

    std::size_t Reader::readFrames(int32_t* interleaved, std::size_t frames) {
      if (position_ > frames_) {
        throw std::runtime_error("the position is unknown after a failed read");
      }
      // A read is at most what fits in the 32-bit counts of AudioToolbox.
      uint64_t const count = std::min<uint64_t>(
          {frames, frames_ - position_,
           std::numeric_limits<uint32_t>::max() / (channels_ * 4)});
      if (count == 0) {
        return 0;
      }
      std::string error;
      if (!read(position_, static_cast<uint32_t>(count), interleaved, error)) {
        position_ =
            std::numeric_limits<uint64_t>::max();  // a failed read moved the
                                                   // file by an unknown amount
        throw std::runtime_error(error);
      }
      position_ += count;
      return static_cast<std::size_t>(count);
    }

    bool Reader::readFramesAt(uint64_t firstFrame, uint32_t count,
                              int32_t* interleaved, std::string& error) {
      if (firstFrame > frames_ || count > frames_ - firstFrame) {
        error = "the range of " + std::to_string(count) +
                " frames from frame " + std::to_string(firstFrame) +
                " is outside the audio, which has " + std::to_string(frames_);
        return false;
      }
      if (!read(firstFrame, count, interleaved, error)) {
        position_ =
            std::numeric_limits<uint64_t>::max();  // unknown: the next
                                                   // sequential read must be
                                                   // told where it is
        return false;
      }
      position_ = firstFrame + count;
      return true;
    }

  }  // namespace audio
}  // namespace bw64
