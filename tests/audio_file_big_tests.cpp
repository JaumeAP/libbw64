// Catch2 test of the audio file layer (include/bw64/audio_file.hpp) around the
// 4 GiB limit of a RIFF file, the same for every backend. It writes real files
// of about 4.3 GB, so it runs only when the environment variable BW64_AUDIO_BIG
// is set (the default CTest run reports it as skipped and passes). The files go
// into BW64_AUDIO_TEST_SCRATCH and are removed afterwards; the test refuses to
// start with less than three times the largest file free.
//
// Expected values come from the specifications, not from the code: ITU-R
// BS.2088 (BW64) and EBU TS 3306 (RF64): the file id is BW64 or RF64, the
// 32-bit RIFF size is 0xFFFFFFFF, ds64 is the first chunk after WAVE with the
// 64-bit RIFF size (the file size - 8) at body offset 0 and the 64-bit data
// size at body offset 8; a plain RIFF file holds sizes up to 0xFFFFFFFF.

#include <catch2/catch_all.hpp>

#include "bw64/audio_file.hpp"

#include <sys/statvfs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

using namespace bw64::audio;

// NOLINTBEGIN(bugprone-chained-comparison): REQUIRE(a == b) expands to Catch2's
// decomposer chain, which the check flags

namespace {

  uint32_t const kChannels = 2;
  uint32_t const kBytesPerFrame = kChannels * 3;  // 24 bits
  uint64_t const k4GiB = 4294967296ull;

  // 24-bit sample of frame f, channel c: a fixed function of the index,
  // left-justified in int32_t.
  int32_t Sample(uint64_t f, uint32_t c) {
    uint32_t const v24 = static_cast<uint32_t>(
        (f * 2654435761ull + c * 40503ull + (f >> 20)) & 0xFFFFFFull);
    return static_cast<int32_t>(
        v24 << 8);  // bit 23 of v24 is the sign: left-justified, the cast keeps
                    // the bits
  }

  std::string Scratch(std::string const& name) {
    return std::string(BW64_AUDIO_TEST_SCRATCH) + "/" + name;
  }

  bool Enabled() { return std::getenv("BW64_AUDIO_BIG") != nullptr; }

  uint64_t FreeBytes() {
    struct statvfs s;
    if (statvfs(BW64_AUDIO_TEST_SCRATCH, &s) != 0) {
      return 0;
    }
    return static_cast<uint64_t>(s.f_bavail) * s.f_frsize;
  }

  uint64_t FileSize(std::string const& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    return f ? static_cast<uint64_t>(f.tellg()) : 0;
  }

  std::string FileId(std::string const& path) {
    std::ifstream f(path, std::ios::binary);
    char id[4] = {};
    f.read(id, 4);
    return std::string(id, 4);
  }

  uint64_t Le(unsigned char const* b, int n) {
    uint64_t v = 0;
    for (int k = 0; k < n; ++k) {
      v |= static_cast<uint64_t>(b[k]) << (8 * k);
    }
    return v;
  }

  // Writes iFrames frames of Sample() in blocks. Stops at the first failure and
  // says where in oStage.
  bool WriteAll(Writer& iWriter, uint64_t iFrames, std::string& oError) {
    uint64_t const block = 1u << 20;
    std::vector<int32_t> data(block * kChannels);
    for (uint64_t f = 0; f < iFrames; f += block) {
      uint64_t const n = std::min(block, iFrames - f);
      for (uint64_t i = 0; i < n; ++i) {
        for (uint32_t c = 0; c < kChannels; ++c) {
          data[i * kChannels + c] = Sample(f + i, c);
        }
      }
      if (!iWriter.writeFrames(data.data(), static_cast<std::size_t>(n),
                               oError)) {
        return false;
      }
    }
    return true;
  }

  // Reads iCount frames from iFirst and compares them with Sample(); the first
  // difference or the read failure as text.
  std::string CheckRange(Reader& iReader, uint64_t iFirst, uint32_t iCount) {
    std::vector<int32_t> got(static_cast<std::size_t>(iCount) * kChannels);
    std::string error;
    if (!iReader.readFramesAt(iFirst, iCount, got.data(), error)) {
      return "read at " + std::to_string(iFirst) + ": " + error;
    }
    for (uint32_t i = 0; i < iCount; ++i) {
      for (uint32_t c = 0; c < kChannels; ++c) {
        if (got[static_cast<std::size_t>(i) * kChannels + c] !=
            Sample(iFirst + i, c)) {
          return "frame " + std::to_string(iFirst + i) + " channel " +
                 std::to_string(c) + " differs";
        }
      }
    }
    return "";
  }

  // First frame, last frame, the frames around the byte 2^32, and every
  // 1000003rd frame.
  std::string CheckSamples(Reader& iReader, uint64_t iFrames) {
    uint64_t const boundary =
        k4GiB / kBytesPerFrame;  // the frame that holds byte 2^32 (it straddles
                                 // it: 2^32 is not a multiple of 6)
    for (uint64_t const first : {uint64_t(0), boundary - 4, iFrames - 8}) {
      std::string const problem = CheckRange(iReader, first, 8);
      if (!problem.empty()) {
        return problem;
      }
    }
    for (uint64_t f = 1; f < iFrames; f += 1000003) {
      std::string const problem = CheckRange(iReader, f, 1);
      if (!problem.empty()) {
        return problem;
      }
    }
    return "";
  }

  // What is wrong with the 64-bit header of a file of iFrames frames, or "":
  // the id, the 32-bit RIFF size, ds64 first, its two sizes.
  std::string Ds64Problem(std::string const& iPath, uint64_t iFrames) {
    std::ifstream file(iPath, std::ios::binary);
    unsigned char h[36];
    if (!file.read(reinterpret_cast<char*>(h), sizeof(h))) {
      return "no header";
    }
    std::string const id(reinterpret_cast<char*>(h), 4);
    if (id != "BW64" && id != "RF64") {
      return "the file id is '" + id + "', not BW64 or RF64";
    }
    if (Le(h + 4, 4) != 0xFFFFFFFFull) {
      return "the 32-bit RIFF size is not 0xFFFFFFFF";
    }
    if (std::string(reinterpret_cast<char*>(h + 8), 4) != "WAVE" ||
        std::string(reinterpret_cast<char*>(h + 12), 4) != "ds64") {
      return "ds64 is not the first chunk after WAVE";
    }
    if (Le(h + 16, 4) < 28) {
      return "ds64 is shorter than 28 bytes";
    }
    if (Le(h + 20, 8) != FileSize(iPath) - 8) {
      return "ds64 riffSize is " + std::to_string(Le(h + 20, 8)) +
             ", not the file size - 8";
    }
    if (Le(h + 28, 8) != iFrames * kBytesPerFrame) {
      return "ds64 dataSize is " + std::to_string(Le(h + 28, 8)) + ", not " +
             std::to_string(iFrames * kBytesPerFrame);
    }
    return "";
  }

  // Same for a plain RIFF file: RIFF, the RIFF size = the file size - 8, no
  // ds64.
  std::string RiffProblem(std::string const& iPath) {
    std::ifstream file(iPath, std::ios::binary);
    unsigned char h[16];
    if (!file.read(reinterpret_cast<char*>(h), sizeof(h))) {
      return "no header";
    }
    if (std::string(reinterpret_cast<char*>(h), 4) != "RIFF") {
      return "the file id is '" + std::string(reinterpret_cast<char*>(h), 4) +
             "', not RIFF";
    }
    if (Le(h + 4, 4) != FileSize(iPath) - 8) {
      return "the RIFF size is " + std::to_string(Le(h + 4, 4)) +
             ", not the file size - 8";
    }
    return "";
  }

  // What is wrong with the bext chunk of the file at iPath (EBU Tech 3285), or
  // "": exactly one, before data, of 602 bytes (no coding history), every field
  // zero except Version (bytes 346, 347), which is 1. The chunks before the
  // data are small, so their 32-bit sizes are walked in the first 64 KiB.
  std::string BextProblem(std::string const& iPath) {
    std::ifstream file(iPath, std::ios::binary);
    std::vector<unsigned char> h(65536);
    file.read(reinterpret_cast<char*>(h.data()),
              static_cast<std::streamsize>(h.size()));
    h.resize(static_cast<std::size_t>(file.gcount()));
    std::size_t at = 12;
    int found = 0;
    while (at + 8 <= h.size()) {
      std::string const id(reinterpret_cast<char*>(&h[at]), 4);
      uint64_t const size = Le(&h[at + 4], 4);
      if (id == "data") {
        return found == 1
                   ? std::string()
                   : "bext is " + std::to_string(found) + " times before data";
      }
      if (id == "bext") {
        ++found;
        if (size != 602 || at + 8 + 602 > h.size()) {
          return "bext is " + std::to_string(size) + " bytes, not 602";
        }
        for (std::size_t k = 0; k < 602; ++k) {
          if (h[at + 8 + k] != (k == 346 ? 1 : 0)) {
            return "bext byte " + std::to_string(k) + " is " +
                   std::to_string(h[at + 8 + k]);
          }
        }
      }
      at += static_cast<std::size_t>(8 + size + (size & 1u));
    }
    return "no data chunk in the first 64 KiB";
  }

  bool StartOk(uint64_t iBytes) {
    if (!Enabled()) {
      WARN("skipped: set BW64_AUDIO_BIG=1 to write files of about 4.3 GB");
      return false;
    }
    REQUIRE(FreeBytes() > 3 * iBytes);
    return true;
  }

}  // namespace

TEST_CASE(
    "AudioFileBig: Bw64 container, data above 4 GiB: ds64, exact counts, "
    "samples around 2^32") {
  uint64_t const frames =
      720000000ull;  // 4.32e9 bytes of data: 2^32 falls inside frame 715827882
  if (!StartOk(frames * kBytesPerFrame)) {
    return;
  }
  INFO(std::string("backend ") + backendName());
  std::string const path = Scratch("big_bw64.wav");
  std::string error;
  auto writer = Writer::create(path, kChannels, 48000, 24, error,
                               Writer::Container::Bw64);
  REQUIRE(writer != nullptr);
  {
    INFO(error);
    REQUIRE(WriteAll(*writer, frames, error));
  }
  CHECK(writer->framesWritten() == frames);
  CHECK((writer->close(error)));
  INFO(error);
  CHECK(Ds64Problem(path, frames) == "");
  {
    // Broadcast Wave above 4 GiB: BW64 + ds64 + bext.
    std::string const bextProblem = BextProblem(path);
    INFO(bextProblem);
    CHECK(bextProblem == "");
  }
  auto reader = Reader::open(path, error);
  INFO(error);
  REQUIRE(reader != nullptr);
  {
    std::vector<char> bext;
    CHECK((reader->chunk(chunkId("bext"), bext) && bext.size() == 602 &&
           bext[346] == 1));
  }
  CHECK(reader->frameCount() == frames);
  CHECK(reader->declaredFrameCount() == frames);
  CHECK(reader->channelCount() == kChannels);
  CHECK(reader->bitDepth() == 24);
  CHECK(CheckSamples(*reader, frames) == "");
  // Negative control: the comparison sees a wrong expected frame count in the
  // header check.
  CHECK(Ds64Problem(path, frames - 1) != "");
  WARN("Bw64 container, written as a stream that crossed 2^32 bytes: file id "
       << FileId(path));
  CHECK((FileId(path) == "BW64" || FileId(path) == "RF64"));
  reader.reset();

  // The same file as an RF64 file (EBU TS 3306: the id RF64 in place of BW64,
  // the same ds64): read as one.
  {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    REQUIRE(file.is_open());
    file.write("RF64", 4);
  }
  CHECK(FileId(path) == "RF64");
  auto rf64 = Reader::open(path, error);
  INFO(error);
  REQUIRE(rf64 != nullptr);
  CHECK(rf64->frameCount() == frames);
  CHECK(rf64->declaredFrameCount() == frames);
  CHECK(CheckSamples(*rf64, frames) == "");
  // And back to BW64.
  rf64.reset();
  {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    file.write("BW64", 4);
  }
  auto bw64 = Reader::open(path, error);
  REQUIRE(bw64 != nullptr);
  CHECK(bw64->frameCount() == frames);
  static_cast<void>(std::remove(path.c_str()));
}

TEST_CASE(
    "AudioFileBig: the file id of small files, per container (not gated: small "
    "files)") {
  INFO(std::string("backend ") + backendName());
  for (Writer::Container const container :
       {Writer::Container::Bw64, Writer::Container::Wave}) {
    std::string const path = Scratch("small_id.wav");
    std::string error;
    auto writer = Writer::create(path, kChannels, 48000, 24, error, container);
    REQUIRE(writer != nullptr);
    REQUIRE(WriteAll(*writer, 1000, error));
    REQUIRE(writer->close(error));
    std::string const id = FileId(path);
    WARN((container == Writer::Container::Bw64 ? "Bw64" : "Wave")
         << " container, small file: file id " << id);
    CHECK((id == "RIFF" || id == "BW64" || id == "RF64"));
    CHECK(BextProblem(path) == "");
    if (container == Writer::Container::Wave) {
      CHECK(id == "RIFF");
    }
    static_cast<void>(std::remove(path.c_str()));
  }
}

TEST_CASE(
    "AudioFileBig: Wave container, data above 4 GiB: a clean refusal or a "
    "valid 64-bit file, never a wrong size") {
  uint64_t const frames = 720000000ull;
  if (!StartOk(frames * kBytesPerFrame)) {
    return;
  }
  INFO(std::string("backend ") + backendName());
  std::string const path = Scratch("big_wave.wav");
  std::string error;
  bool refused = false;
  std::string stage;
  auto writer = Writer::create(path, kChannels, 48000, 24, error,
                               Writer::Container::Wave);
  if (writer == nullptr) {
    refused = true;
    stage = "create";
  } else if (!WriteAll(*writer, frames, error)) {
    refused = true;
    stage = "write";
  } else if (!writer->close(error)) {
    refused = true;
    stage = "close";
  }
  if (refused) {
    WARN("Wave container above 4 GiB: refused at " << stage << ": " << error);
    CHECK(!error.empty());
    static_cast<void>(std::remove(path.c_str()));
    return;
  }
  // Not refused: the file must be right. A plain RIFF cannot hold the size, so
  // it must be a 64-bit file.
  std::string const header = Ds64Problem(path, frames);
  WARN("Wave container above 4 GiB: written as a 64-bit file: "
       << (header.empty() ? "valid ds64 header" : header));
  CHECK(header == "");
  CHECK(BextProblem(path) == "");
  auto reader = Reader::open(path, error);
  INFO(error);
  REQUIRE(reader != nullptr);
  CHECK(reader->frameCount() == frames);
  CHECK(reader->declaredFrameCount() == frames);
  CHECK(CheckSamples(*reader, frames) == "");
  static_cast<void>(std::remove(path.c_str()));
}

TEST_CASE(
    "AudioFileBig: Wave container, data just below 4 GiB: a plain RIFF file "
    "that round-trips") {
  uint64_t const frames =
      715000000ull;  // 4.29e9 bytes: with the headers the file stays below 2^32
  if (!StartOk(frames * kBytesPerFrame)) {
    return;
  }
  INFO(std::string("backend ") + backendName());
  std::string const path = Scratch("big_wave_below.wav");
  std::string error;
  auto writer = Writer::create(path, kChannels, 48000, 24, error,
                               Writer::Container::Wave);
  REQUIRE(writer != nullptr);
  {
    INFO(error);
    REQUIRE(WriteAll(*writer, frames, error));
  }
  CHECK((writer->close(error)));
  INFO(error);
  CHECK(FileSize(path) < k4GiB);
  CHECK(RiffProblem(path) == "");
  CHECK(BextProblem(path) == "");
  auto reader = Reader::open(path, error);
  INFO(error);
  REQUIRE(reader != nullptr);
  CHECK(reader->frameCount() == frames);
  CHECK(reader->declaredFrameCount() == frames);
  // The last frames and every 1000003rd one (the 2^32 boundary is not reached).
  CHECK(CheckRange(*reader, 0, 8) == "");
  CHECK(CheckRange(*reader, frames - 8, 8) == "");
  for (uint64_t f = 1; f < frames; f += 1000003) {
    REQUIRE(CheckRange(*reader, f, 1) == "");
  }
  // Negative control: it is not a 64-bit file.
  CHECK(Ds64Problem(path, frames) != "");
  static_cast<void>(std::remove(path.c_str()));
}

// NOLINTEND(bugprone-chained-comparison)
