// Shared helpers of the audio file tests: the bytes of a WAVE file written from
// the specification, reading and writing helpers, and the scratch folder.

#pragma once

#include <catch2/catch_all.hpp>

#include "bw64/audio_file.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#define CHECK_WITH(condition, message) \
  do {                                 \
    INFO(message);                     \
    CHECK(condition);                  \
  } while (0)

namespace bw64_test {

  using bw64::audio::backendName;
  using bw64::audio::Reader;
  using bw64::audio::Writer;

  inline std::string SelfcheckFormat(char const* format, long value) {
    char text[128];
    static_cast<void>(std::snprintf(text, sizeof(text), format, value));
    return text;
  }

  namespace ScratchSupport {

    inline std::string ScratchPath(std::string const& name) {
      return std::string(BW64_AUDIO_TEST_SCRATCH) + "/" + name;
    }

  }  // namespace ScratchSupport

  using Bytes = std::vector<uint8_t>;

  // NOLINTBEGIN(bugprone-throwing-static-initialization,cert-err58-cpp):
  // backendName() returns a string literal and the comparison cannot throw
  inline char const* const kBackend = backendName();
  inline bool const kLibbw64 = std::string_view(kBackend) == "libbw64";
  // NOLINTEND(bugprone-throwing-static-initialization,cert-err58-cpp)

  // ---------------------------------------------------------------------------------------------
  // The bytes of a WAVE file
  // ---------------------------------------------------------------------------------------------

  inline void PutU16(Bytes& oBytes, uint32_t iValue) {
    oBytes.push_back(static_cast<uint8_t>(iValue));
    oBytes.push_back(static_cast<uint8_t>(iValue >> 8));
  }

  inline void PutU32(Bytes& oBytes, uint32_t iValue) {
    PutU16(oBytes, iValue);
    PutU16(oBytes, iValue >> 16);
  }

  inline void PutId(Bytes& oBytes, char const (&iId)[5]) {
    oBytes.insert(oBytes.end(), iId, iId + 4);
  }

  // id, size, body, and the pad byte of an odd body.
  inline Bytes Chunk(char const (&iId)[5], Bytes const& iBody) {
    Bytes chunk;
    PutId(chunk, iId);
    PutU32(chunk, static_cast<uint32_t>(iBody.size()));
    chunk.insert(chunk.end(), iBody.begin(), iBody.end());
    if (iBody.size() % 2 != 0) {
      chunk.push_back(0);
    }
    return chunk;
  }

  // A data chunk whose header declares iDeclared bytes while iBody is all it
  // holds (no pad).
  inline Bytes DataChunk(uint32_t iDeclared, Bytes const& iBody) {
    Bytes chunk;
    PutId(chunk, "data");
    PutU32(chunk, iDeclared);
    chunk.insert(chunk.end(), iBody.begin(), iBody.end());
    return chunk;
  }

  // The body of fmt: WAVE_FORMAT_PCM or another tag in 16 bytes, or
  // WAVE_FORMAT_EXTENSIBLE in 40 with iSubTag as the first two bytes of the
  // sub-format GUID (1 is PCM, 3 is float). The parameters are the fields of
  // the fmt chunk in file order and the tests call this with literals.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  inline Bytes Fmt(uint32_t iTag, uint32_t iChannels, uint32_t iRate,
                   uint32_t iBits, bool iExtensible = false,
                   uint32_t iSubTag = 1) {
    uint32_t const align = iChannels * (iBits / 8);
    Bytes fmt;
    PutU16(fmt, iExtensible ? 0xFFFE : iTag);
    PutU16(fmt, iChannels);
    PutU32(fmt, iRate);
    PutU32(fmt, iRate * align);
    PutU16(fmt, align);
    PutU16(fmt, iBits);
    if (iExtensible) {
      PutU16(fmt, 22);
      PutU16(fmt, iBits);  // valid bits
      PutU32(fmt, 0x3F);  // channel mask
      PutU16(fmt, iSubTag);  // the GUID: the tag, then 00 00 00 00 10 00 80 00
                             // 00 AA 00 38 9B 71
      uint8_t const guid[14] = {0, 0, 0,    0, 0x10, 0,    0x80,
                                0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
      fmt.insert(fmt.end(), guid, guid + 14);
    }
    return fmt;
  }

  // RIFF, its size (the rest of the file), WAVE and the chunks, each as given.
  inline Bytes Riff(std::vector<Bytes> const& iChunks) {
    Bytes body;
    PutId(body, "WAVE");
    for (Bytes const& chunk : iChunks) {
      body.insert(body.end(), chunk.begin(), chunk.end());
    }
    Bytes file;
    PutId(file, "RIFF");
    PutU32(file, static_cast<uint32_t>(body.size()));
    file.insert(file.end(), body.begin(), body.end());
    return file;
  }

  // The body of a chna with one entry for each of iTracks tracks (AudioToolbox
  // and libbw64 both want numTracks to be the tracks of the file): 4 bytes
  // (numTracks, numUids) and 40 an entry (track index, uid of 12, track ref of
  // 14, pack ref of 11, pad).
  inline Bytes ChnaBody(uint32_t iTracks) {
    Bytes chna;
    PutU16(chna, iTracks);
    PutU16(chna, iTracks);
    for (uint32_t t = 1; t <= iTracks; ++t) {
      PutU16(chna, t);
      for (std::string const& text :
           {"ATU_0000000" + std::to_string(t),
            "AT_00010001_0" + std::to_string(t), std::string("AP_00010001")}) {
        chna.insert(chna.end(), text.begin(), text.end());
      }
      chna.push_back(0);
    }
    return chna;
  }

  // The samples as the data chunk holds them: iBits / 8 little-endian
  // two's-complement bytes of each.
  inline Bytes Encode(std::vector<int64_t> const& iValues, uint32_t iBits) {
    Bytes bytes;
    for (int64_t const value : iValues) {
      uint32_t const u = static_cast<uint32_t>(value);
      for (uint32_t k = 0; k < iBits / 8; ++k) {
        bytes.push_back(static_cast<uint8_t>(u >> (8 * k)));
      }
    }
    return bytes;
  }

  // A sample value of iBits as the reader hands it back: left-justified in
  // int32_t.
  inline int32_t LeftJustified(int64_t iValue, uint32_t iBits) {
    return static_cast<int32_t>(iValue *
                                (static_cast<int64_t>(1) << (32 - iBits)));
  }

  inline bool WriteBytes(std::string const& iPath, Bytes const& iBytes) {
    std::ofstream file(iPath, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<char const*>(iBytes.data()),
               static_cast<std::streamsize>(iBytes.size()));
    return static_cast<bool>(file);
  }

  inline Bytes ReadBytes(std::string const& iPath) {
    std::ifstream file(iPath, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(file)),
                 std::istreambuf_iterator<char>());
  }

  // The extremes and a few values in between, for each depth: the lowest, the
  // highest, 0, -1, 1 and others.
  inline std::vector<int64_t> Values(uint32_t iBits) {
    int64_t const high = (static_cast<int64_t>(1) << (iBits - 1)) - 1;
    int64_t const low = -high - 1;
    int64_t const mid = high / 3 + 5;
    return {low,      high, 0,    -1,  1,    mid,  -mid,  low + 1,
            high - 1, 256,  -256, 255, -255, 0x7F, -0x80, low / 2};
  }

  // ---------------------------------------------------------------------------------------------
  // Reading what a reader holds
  // ---------------------------------------------------------------------------------------------

  // Every frame of iReader through readFrames in blocks of 3 (they do not
  // divide the length), then the end. Empty and oWhy filled when a read fails
  // or the end does not come.
  inline std::vector<int32_t> ReadAll(Reader& iReader, std::string& oWhy) {
    std::vector<int32_t> samples;
    std::vector<int32_t> block(static_cast<std::size_t>(3) *
                               iReader.channelCount());
    try {
      for (;;) {
        std::size_t const n = iReader.readFrames(block.data(), 3);
        if (n == 0) {
          break;
        }
        samples.insert(samples.end(), block.begin(),
                       block.begin() + static_cast<std::ptrdiff_t>(
                                           n * iReader.channelCount()));
      }
    } catch (std::exception const& e) {
      oWhy = e.what();
      return {};
    }
    return samples;
  }

  // The index of the first difference between two sample lists, or -1 when they
  // are the same.
  inline long FirstDifference(std::vector<int32_t> const& iA,
                              std::vector<int32_t> const& iB) {
    if (iA.size() != iB.size()) {
      return static_cast<long>(std::min(iA.size(), iB.size()));
    }
    for (std::size_t i = 0; i < iA.size(); ++i) {
      if (iA[i] != iB[i]) {
        return static_cast<long>(i);
      }
    }
    return -1;
  }

  inline std::vector<int32_t> Expected(std::vector<int64_t> const& iValues,
                                       uint32_t iBits) {
    std::vector<int32_t> expected;
    expected.reserve(iValues.size());
    for (int64_t const value : iValues) {
      expected.push_back(LeftJustified(value, iBits));
    }
    return expected;
  }

  // ---------------------------------------------------------------------------------------------
  // The header of a Wave file, by the specification
  // ---------------------------------------------------------------------------------------------

  // The offset and the width are both sizes and are always written in this
  // order. NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  inline uint32_t Le(Bytes const& iBytes, std::size_t iAt, std::size_t iWidth) {
    uint32_t value = 0;
    for (std::size_t k = 0; k < iWidth; ++k) {
      value |= static_cast<uint32_t>(iBytes[iAt + k]) << (8 * k);
    }
    return value;
  }

  // What is wrong with iFile as a plain RIFF/WAVE file of iFrames frames, or an
  // empty string: RIFF and WAVE, the RIFF size (file size - 8), fmt as PCM or
  // EXTENSIBLE with the PCM sub-format, channels, rate, byte rate, block align,
  // bits, the data size, and chunks that follow one another to the last byte.
  // The expected format fields are plain integers in the order of the fmt chunk
  // and the tests pass them by field.
  // NOLINTBEGIN(bugprone-easily-swappable-parameters)
  inline std::string WaveProblem(Bytes const& iFile, uint32_t iChannels,
                                 uint32_t iRate, uint32_t iBits,
                                 uint64_t iFrames) {
    // NOLINTEND(bugprone-easily-swappable-parameters)
    if (iFile.size() < 12 ||
        std::string(iFile.begin(), iFile.begin() + 4) != "RIFF" ||
        std::string(iFile.begin() + 8, iFile.begin() + 12) != "WAVE") {
      return "the file does not start with RIFF and WAVE";
    }
    if (Le(iFile, 4, 4) != iFile.size() - 8) {
      return "the RIFF size is " + std::to_string(Le(iFile, 4, 4)) +
             ", not the file size - 8 (" + std::to_string(iFile.size() - 8) +
             ")";
    }
    uint32_t const align = iChannels * (iBits / 8);
    bool fmt = false;
    bool data = false;
    std::size_t at = 12;
    while (at + 8 <= iFile.size()) {
      uint32_t const size = Le(iFile, at + 4, 4);
      std::size_t const body = at + 8;
      if (body + size > iFile.size()) {
        return "a chunk ends after the end of the file";
      }
      std::string const id(iFile.begin() + static_cast<std::ptrdiff_t>(at),
                           iFile.begin() + static_cast<std::ptrdiff_t>(at) + 4);
      if (id == "fmt ") {
        fmt = true;
        uint32_t const tag = Le(iFile, body, 2);
        if (tag == 1 ? size != 16
                     : (tag != 0xFFFE || size != 40 ||
                        Le(iFile, body + 24, 2) != 1 ||
                        Le(iFile, body + 18, 2) > iBits)) {
          return "fmt is neither WAVE_FORMAT_PCM nor WAVE_FORMAT_EXTENSIBLE "
                 "with the PCM sub-format";
        }
        if (Le(iFile, body + 2, 2) != iChannels ||
            Le(iFile, body + 4, 4) != iRate ||
            Le(iFile, body + 8, 4) != iRate * align ||
            Le(iFile, body + 12, 2) != align ||
            Le(iFile, body + 14, 2) != iBits) {
          return "fmt holds another channel count, sample rate, byte rate, "
                 "block align or bit depth";
        }
      } else if (id == "data") {
        data = true;
        if (size != iFrames * align) {
          return "the data size is " + std::to_string(size) + ", not " +
                 std::to_string(iFrames * align);
        }
      }
      at = body + size + (size & 1u);
    }
    if (at != iFile.size()) {
      return "the chunks do not end at the end of the file";
    }
    return fmt && data ? std::string() : "fmt or data is missing";
  }

  // ---------------------------------------------------------------------------------------------
  // What the writer is given
  // ---------------------------------------------------------------------------------------------

  // A left-justified sample for frame iFrame, channel iChannel: the extremes,
  // small values and values with the bits below any depth set.
  inline int32_t Sample(std::size_t iFrame, std::size_t iChannel) {
    std::size_t const i = iFrame * 5 + iChannel;
    switch (i % 8) {
      case 0:
        return INT32_MIN;
      case 1:
        return INT32_MAX;  // all the low bits set: a depth below 32 drops them
      case 2:
        return 0;
      case 3:
        return -1;
      case 4:
        return 1;
      case 5:
        return static_cast<int32_t>(static_cast<uint32_t>(i) * 2654435761u);
      case 6:
        return -static_cast<int32_t>(i * 7919);
      default:
        return 0x12345678;
    }
  }

  // What the file holds of a sample: the bits below the depth are dropped.
  inline int32_t Kept(int32_t iSample, uint32_t iBits) {
    return static_cast<int32_t>(static_cast<uint32_t>(iSample) &
                                (~static_cast<uint32_t>(0) << (32 - iBits)));
  }

  struct Written {
    std::vector<int32_t> given;  // what writeFrames was given
    std::vector<int32_t> kept;  // what the file must hold
  };

  // Writes iFrames frames in calls of 1, 333 and the rest (and an empty one)
  // and returns the samples. The channel count, the depth and the frame count
  // are plain integers and the tests pass them in this order.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  inline bool WriteSamples(Writer& iWriter, uint32_t iChannels, uint32_t iBits,
                           std::size_t iFrames, Written& oWritten,
                           std::string& oError) {
    for (std::size_t f = 0; f < iFrames; ++f) {
      for (uint32_t c = 0; c < iChannels; ++c) {
        oWritten.given.push_back(Sample(f, c));
        oWritten.kept.push_back(Kept(Sample(f, c), iBits));
      }
    }
    std::size_t const parts[4] = {1, 333, 0, iFrames - 334};
    std::size_t at = 0;
    for (std::size_t const part : parts) {
      if (!iWriter.writeFrames(oWritten.given.data() + at * iChannels, part,
                               oError)) {
        return false;
      }
      at += part;
    }
    return true;
  }

}  // namespace bw64_test
