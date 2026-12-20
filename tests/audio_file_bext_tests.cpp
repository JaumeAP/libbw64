// Catch2 selfcheck of the Broadcast Wave bext chunk (EBU Tech 3285) of the
// audio file layer (include/bw64/audio_file.hpp): the chunk every writer emits
// and the chunks the reader hands back. The files are written into
// BW64_AUDIO_TEST_SCRATCH.

#include <catch2/catch_all.hpp>

#include "audio_file_test_support.hpp"
#include "bw64/audio_file.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace bw64::audio;
using namespace bw64_test;

// NOLINTBEGIN(bugprone-chained-comparison): REQUIRE(a == b) expands to Catch2's
// decomposer chain, which the check flags

namespace {

  // What is wrong with the bext chunk of iFile, or an empty string: the chunks
  // before the data are walked by their 32-bit sizes; bext must be there once,
  // before data, of 602 bytes (Tech 3285: 256 + 32 + 32 + 10 + 8 + 4 + 4 + 2 +
  // 64 + 10 + 180, no coding history) and with every field zero except Version
  // (bytes 346 and 347), which is 1.
  std::string BextProblem(Bytes const& iFile) {
    std::size_t at = 12;
    int found = 0;
    while (at + 8 <= iFile.size()) {
      std::string const id(iFile.begin() + static_cast<std::ptrdiff_t>(at),
                           iFile.begin() + static_cast<std::ptrdiff_t>(at) + 4);
      uint32_t const size = Le(iFile, at + 4, 4);
      if (id == "data") {
        return found == 1
                   ? std::string()
                   : "bext is " + std::to_string(found) + " times before data";
      }
      if (id == "bext") {
        ++found;
        if (size != 602 || at + 8 + 602 > iFile.size()) {
          return "bext is " + std::to_string(size) + " bytes, not 602";
        }
        for (std::size_t k = 0; k < 602; ++k) {
          uint8_t const expected = k == 346 ? 1 : 0;
          if (iFile[at + 8 + k] != expected) {
            return "bext byte " + std::to_string(k) + " is " +
                   std::to_string(iFile[at + 8 + k]) + ", not " +
                   std::to_string(expected);
          }
        }
      }
      at += 8 + size + (size & 1u);
    }
    return "no data chunk";
  }

}  // namespace

TEST_CASE(
    "AudioFile: every file written is Broadcast Wave: a zero bext of 602 bytes "
    "before the data, both containers") {
  INFO(std::string("backend ") + kBackend);
  for (Writer::Container const container :
       {Writer::Container::Bw64, Writer::Container::Wave}) {
    for (uint32_t const bits : {16u, 24u, 32u}) {
      INFO("container " << (container == Writer::Container::Wave ? "Wave"
                                                                 : "Bw64")
                        << ", " << bits << " bits");
      std::string const path = ScratchSupport::ScratchPath("adm_bext.wav");
      std::string error;
      auto writer = Writer::create(path, 2, 48000, bits, error, container);
      REQUIRE(writer != nullptr);
      Written written;
      REQUIRE(WriteSamples(*writer, 2, bits, 1000, written, error));
      REQUIRE(writer->close(error));
      Bytes const file = ReadBytes(path);
      std::string const problem = BextProblem(file);
      CHECK_WITH(problem.empty(), problem);
      // The reader hands the chunk back, and the samples are still bit exact.
      auto reader = Reader::open(path, error);
      REQUIRE(reader != nullptr);
      std::vector<char> body;
      CHECK((reader->chunk(chunkId("bext"), body) && body.size() == 602 &&
             body[346] == 1));
      CHECK((FirstDifference(ReadAll(*reader, error), written.kept) == -1));
      // Negative control: the check sees a changed field, a missing chunk and a
      // wrong size.
      Bytes bad = file;
      for (std::size_t at = 12; at + 8 < bad.size();
           at += 8 + Le(bad, at + 4, 4) + (Le(bad, at + 4, 4) & 1u)) {
        if (std::string(bad.begin() + static_cast<std::ptrdiff_t>(at),
                        bad.begin() + static_cast<std::ptrdiff_t>(at) + 4) ==
            "bext") {
          Bytes changed = bad;
          changed[at + 8 + 100] = 1;  // inside Description
          CHECK((!BextProblem(changed).empty()));
          changed = bad;
          changed[at + 8 + 346] = 0;  // Version
          CHECK((!BextProblem(changed).empty()));
          changed = bad;
          changed[at] = 'x';  // the id: no bext
          CHECK((!BextProblem(changed).empty()));
          changed = bad;
          changed[at + 4] = 0x58;  // size 600
          CHECK((!BextProblem(changed).empty()));
          break;
        }
      }
      // The caller cannot set it.
      error.clear();
      auto second = Writer::create(path, 2, 48000, bits, error, container);
      REQUIRE(second != nullptr);
      CHECK((!second->setChunk(chunkId("bext"), std::vector<char>(602, 0),
                               error) &&
             !error.empty()));
      CHECK((second->close(error)));
      CHECK((BextProblem(ReadBytes(path)).empty()));
      static_cast<void>(std::remove(path.c_str()));
    }
  }
}

TEST_CASE(
    "AudioFile: a file with a bext chunk of non-zero fields, with a coding "
    "history, or with none is read bit exact") {
  INFO(std::string("backend ") + kBackend);
  std::vector<int64_t> const values = {8388607, -8388608, 5, -5, 0, 77};
  Bytes bext(602, 0);
  for (std::size_t k = 0; k < 602; ++k) {
    bext[k] = static_cast<uint8_t>(1 + k % 251);  // every field set
  }
  bext[346] = 2;  // Version 2
  bext[347] = 0;
  std::string const history = "A=PCM,F=48000,W=24,M=stereo,T=test\r\n";
  Bytes withHistory = bext;
  withHistory.insert(withHistory.end(), history.begin(),
                     history.end());  // 602 + 36: even
  std::string const path = ScratchSupport::ScratchPath("adm_bext_read.wav");
  for (Bytes const& body : {bext, withHistory}) {
    REQUIRE(WriteBytes(
        path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)), Chunk("bext", body),
                    Chunk("data", Encode(values, 24))})));
    std::string error;
    auto reader = Reader::open(path, error);
    {
      INFO("Open: " << error);
      REQUIRE(reader != nullptr);
    }
    CHECK(
        (reader->frameCount() == 3 &&
         FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
    std::vector<char> got;
    CHECK((reader->chunk(chunkId("bext"), got) &&
           got == std::vector<char>(body.begin(), body.end())));
  }
  // No bext at all (a WAV that is not Broadcast Wave) is read as before.
  REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)),
                                 Chunk("data", Encode(values, 24))})));
  std::string error;
  auto reader = Reader::open(path, error);
  REQUIRE(reader != nullptr);
  std::vector<char> got;
  CHECK((!reader->chunk(chunkId("bext"), got) &&
         FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
  static_cast<void>(std::remove(path.c_str()));
}

// NOLINTEND(bugprone-chained-comparison)
