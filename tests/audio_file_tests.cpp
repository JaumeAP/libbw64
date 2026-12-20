// Catch2 selfcheck of the audio file layer (include/bw64/audio_file.hpp), the
// same for every backend (the CMake option BW64_AUDIO_BACKEND: AudioToolbox or
// libbw64): Reader on files written here byte by byte from the WAVE
// specification (no backend writes them), and Writer read back through the
// reader and, for the Wave container, parsed as bytes. What a backend does not
// do is a WARN or an INFO that says so. The files are written into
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

// ---------------------------------------------------------------------------------------------
// The reader
// ---------------------------------------------------------------------------------------------

TEST_CASE("AudioFile: reads integer PCM of 16, 24 and 32 bits, bit exact") {
  INFO(std::string("backend ") + kBackend);
  for (uint32_t const bits : {16u, 24u, 32u}) {
    INFO("bits " << bits);
    std::vector<int64_t> const values = Values(bits);
    std::string const path = ScratchSupport::ScratchPath(
        "adm_bwf_audio_io_pcm" + std::to_string(bits) + ".wav");
    Bytes const file = Riff({Chunk("fmt ", Fmt(1, 2, 96000, bits)),
                             Chunk("data", Encode(values, bits))});
    REQUIRE(WriteBytes(path, file));

    std::string error;
    auto reader = Reader::open(path, error);
    {
      INFO("Open: " << error);
      REQUIRE(reader != nullptr);
    }
    CHECK((reader->channelCount() == 2 && reader->sampleRate() == 96000 &&
           reader->bitDepth() == bits));
    CHECK((reader->frameCount() == values.size() / 2 &&
           reader->declaredFrameCount() == values.size() / 2));

    // In blocks of 3 frames: the samples are the values left-justified, to the
    // last bit.
    std::vector<int32_t> const read = ReadAll(*reader, error);
    CHECK_WITH((FirstDifference(read, Expected(values, bits)) == -1),
               SelfcheckFormat("sample %ld differs",
                               FirstDifference(read, Expected(values, bits))));
    // Negative control: a list with one sample changed is a difference.
    std::vector<int32_t> changed = read;
    changed[5] ^= 1 << (32 - bits);
    CHECK((FirstDifference(changed, Expected(values, bits)) == 5));

    // By range, in any order, and the sequential read goes on after the range.
    std::vector<int32_t> block(static_cast<std::size_t>(8) * 2);
    CHECK((reader->readFramesAt(0, 8, block.data(), error)));
    CHECK((std::vector<int32_t>(block.begin(), block.end()) ==
           Expected(values, bits)));
    CHECK((reader->readFramesAt(3, 4, block.data(), error)));
    CHECK((std::vector<int32_t>(block.begin(), block.begin() + 8) ==
           Expected({values.begin() + 6, values.begin() + 14}, bits)));
    CHECK((reader->readFrames(block.data(), 1) == 1 &&
           block[0] == LeftJustified(values[14], bits) &&
           block[1] == LeftJustified(values[15], bits)));
    CHECK((reader->readFrames(block.data(), 1) == 0));
    // The end: an empty range at the end is fine, one frame past it is refused
    // with a message, and the reader is still usable.
    CHECK((reader->readFramesAt(8, 0, block.data(), error)));
    error.clear();
    CHECK((!reader->readFramesAt(7, 2, block.data(), error) &&
           error.find("outside") != std::string::npos));
    CHECK((!reader->readFramesAt(9, 0, block.data(), error)));
    CHECK((reader->readFramesAt(7, 1, block.data(), error) &&
           block[0] == LeftJustified(values[14], bits)));
    static_cast<void>(std::remove(path.c_str()));
  }
}

TEST_CASE("AudioFile: reads WAVE_FORMAT_EXTENSIBLE with the PCM sub-format") {
  INFO(std::string("backend ") + kBackend);
  for (uint32_t const bits : {16u, 24u, 32u}) {
    std::vector<int64_t> const values =
        Values(bits);  // 16 values: 8 frames of 2, or 4 frames of 4... as 6
                       // channels: 2 frames and 4 values over
    std::vector<int64_t> const six(values.begin(), values.begin() + 12);
    std::string const path = ScratchSupport::ScratchPath(
        "adm_bwf_audio_io_ext" + std::to_string(bits) + ".wav");
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 6, 48000, bits, true)),
                                   Chunk("data", Encode(six, bits))})));
    std::string error;
    auto reader = Reader::open(path, error);
    {
      INFO("Open: " << error);
      REQUIRE(reader != nullptr);
    }
    CHECK((reader->channelCount() == 6 && reader->sampleRate() == 48000 &&
           reader->bitDepth() == bits && reader->frameCount() == 2));
    std::vector<int32_t> const read = ReadAll(*reader, error);
    CHECK((FirstDifference(read, Expected(six, bits)) == -1));
    static_cast<void>(std::remove(path.c_str()));
  }
}

TEST_CASE("AudioFile: refuses what is not integer PCM, or not a WAVE file") {
  INFO(std::string("backend ") + kBackend);
  std::string error;
  std::vector<int64_t> const values = {1, 2, 3, 4};
  struct Case {
    char const* name;
    Bytes file;
  };
  std::vector<Case> const cases = {
      {"float 32", Riff({Chunk("fmt ", Fmt(3, 2, 48000, 32)),
                         Chunk("data", Encode(values, 32))})},
      {"float in EXTENSIBLE",
       Riff({Chunk("fmt ", Fmt(1, 2, 48000, 32, true, 3)),
             Chunk("data", Encode(values, 32))})},
      {"A-law", Riff({Chunk("fmt ", Fmt(6, 2, 8000, 8)),
                      Chunk("data", Bytes{1, 2, 3, 4})})},
      {"PCM of 8 bits", Riff({Chunk("fmt ", Fmt(1, 2, 8000, 8)),
                              Chunk("data", Bytes{1, 2, 3, 4})})},
      {"no fmt chunk", Riff({Chunk("data", Encode(values, 24))})},
      {"not a WAVE file", Bytes{'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r',
                                'l', 'd', '!', '!', '!', '!', '!'}},
      {"empty file", Bytes{}},
  };
  for (Case const& c : cases) {
    INFO(c.name);
    std::string const path =
        ScratchSupport::ScratchPath("adm_bwf_audio_io_refused.wav");
    REQUIRE(WriteBytes(path, c.file));
    error.clear();
    CHECK((Reader::open(path, error) == nullptr && !error.empty()));
    static_cast<void>(std::remove(path.c_str()));
  }
  // No data chunk: libbw64 refuses the file, AudioToolbox opens it as an audio
  // of no frames; either way there is no audio.
  {
    std::string const noData =
        ScratchSupport::ScratchPath("adm_bwf_audio_io_nodata.wav");
    REQUIRE(WriteBytes(noData, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24))})));
    auto reader = Reader::open(noData, error);
    CHECK((reader == nullptr ? !error.empty() : reader->frameCount() == 0));
    static_cast<void>(std::remove(noData.c_str()));
  }
  // Negative control: the PCM case that differs from "float 32" in its tag only
  // is read.
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_refused.wav");
  REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 32)),
                                 Chunk("data", Encode(values, 32))})));
  CHECK((Reader::open(path, error) != nullptr));
  static_cast<void>(std::remove(path.c_str()));
  // A file that is not there.
  CHECK(
      (Reader::open(ScratchSupport::ScratchPath("adm_bwf_audio_io_missing.wav"),
                    error) == nullptr &&
       !error.empty()));
}

TEST_CASE("AudioFile: a data chunk shorter than it declares") {
  INFO(std::string("backend ") + kBackend);
  // 24 bits, 2 channels: 6 bytes a frame. The header declares 100 frames; the
  // file holds 60 and two bytes of a 61st.
  std::vector<int64_t> values;
  values.reserve(120);
  for (int i = 0; i < 120; ++i) {
    values.push_back(i % 2 == 0 ? 8388607 - i : -8388608 + i);
  }
  Bytes body = Encode(values, 24);
  body.push_back(0x11);
  body.push_back(0x22);
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_cut.wav");
  REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)),
                                 DataChunk(100 * 6, body)})));
  std::string error;
  auto reader = Reader::open(path, error);
  {
    INFO("Open: " << error);
    REQUIRE(reader != nullptr);
  }
  CHECK((reader->frameCount() == 60));
  CHECK((reader->declaredFrameCount() == 100));
  CHECK((reader->frameCount() < reader->declaredFrameCount()));
  std::vector<int32_t> const read = ReadAll(*reader, error);
  CHECK((FirstDifference(read, Expected(values, 24)) == -1));
  std::vector<int32_t> block(2);
  CHECK((!reader->readFramesAt(60, 1, block.data(), error)));
  static_cast<void>(std::remove(path.c_str()));

  // Negative control: the same audio in a whole file is not shorter than it
  // declares.
  REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)),
                                 Chunk("data", Encode(values, 24))})));
  auto whole = Reader::open(path, error);
  REQUIRE(whole != nullptr);
  CHECK((whole->frameCount() == 60 && whole->declaredFrameCount() == 60 &&
         !(whole->frameCount() < whole->declaredFrameCount())));
  static_cast<void>(std::remove(path.c_str()));
}

TEST_CASE("AudioFile: chunks before and after the data, present and absent") {
  INFO(std::string("backend ") + kBackend);
  // 24 bits, mono, 3 frames: a data chunk of 9 bytes, odd, so a pad byte
  // follows it before axml.
  std::vector<int64_t> const values = {8388607, -8388608, 5};
  Bytes const chna = ChnaBody(1);
  Bytes const axml = {'<', 'a', 'd', 'm', '/', '>', '\n'};  // odd: 7 bytes
  Bytes const dbmd = {1, 2, 3, 4, 5, 6, 7, 8};
  Bytes const empty = {};
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_chunks.wav");
  REQUIRE(WriteBytes(
      path, Riff({Chunk("fmt ", Fmt(1, 1, 48000, 24)), Chunk("chna", chna),
                  Chunk("data", Encode(values, 24)), Chunk("axml", axml),
                  Chunk("dbmd", dbmd), Chunk("zero", empty)})));
  std::string error;
  auto reader = Reader::open(path, error);
  {
    INFO("Open: " << error);
    REQUIRE(reader != nullptr);
  }
  CHECK((reader->frameCount() == 3));
  std::vector<char> body;
  CHECK((reader->chunk(chunkId("chna"), body) &&
         body == std::vector<char>(chna.begin(), chna.end())));
  CHECK((reader->chunk(chunkId("axml"), body) &&
         body == std::vector<char>(axml.begin(), axml.end())));
  CHECK((reader->chunk(chunkId("dbmd"), body) &&
         body == std::vector<char>(dbmd.begin(), dbmd.end())));
  CHECK((reader->chunk(chunkId("zero"), body) && body.empty()));
  // Absent: an id the file does not have, and the one that is there under
  // another case.
  CHECK((!reader->chunk(chunkId("zzzz"), body)));
  CHECK((!reader->chunk(chunkId("AXML"), body)));
  // The audio before and after them is untouched.
  CHECK((FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
  static_cast<void>(std::remove(path.c_str()));

  // Negative control: a file without chunks has none of them.
  REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 1, 48000, 24)),
                                 Chunk("data", Encode(values, 24))})));
  auto plain = Reader::open(path, error);
  REQUIRE(plain != nullptr);
  CHECK((!plain->chunk(chunkId("chna"), body) &&
         !plain->chunk(chunkId("axml"), body)));
  static_cast<void>(std::remove(path.c_str()));
}

// ---------------------------------------------------------------------------------------------
// The writer
// ---------------------------------------------------------------------------------------------

TEST_CASE("AudioFile: writer round trip, bit exact, in both containers") {
  INFO(std::string("backend ") + kBackend);
  std::size_t const frames = 1000;
  uint32_t const channels = 3;
  for (Writer::Container const container :
       {Writer::Container::Bw64, Writer::Container::Wave}) {
    bool const wave = container == Writer::Container::Wave;
    for (uint32_t const bits : {16u, 24u, 32u}) {
      INFO((wave ? "Wave" : "Bw64") << " " << bits << " bits");
      std::string const path = ScratchSupport::ScratchPath(
          std::string("adm_bwf_audio_io_rt_") + (wave ? "wave" : "bw64") +
          std::to_string(bits) + ".wav");
      std::string error;
      auto writer =
          Writer::create(path, channels, 44100, bits, error, container);
      REQUIRE(writer != nullptr);
      Written written;
      REQUIRE(WriteSamples(*writer, channels, bits, frames, written, error));
      CHECK((writer->framesWritten() == frames));

      std::vector<char> const axml = {'<', 'x', '>', 'o',
                                      'd', 'd', '!'};  // odd
      std::vector<char> const dbmd = {9, 8, 7, 6};
      Bytes const chnaBytes = ChnaBody(channels);
      std::vector<char> const chna(chnaBytes.begin(), chnaBytes.end());
      CHECK((writer->setChunk(chunkId("axml"), {'o', 'l', 'd'}, error)));
      CHECK((writer->setChunk(chunkId("axml"), axml,
                              error)));  // the second call replaces the first
      CHECK((writer->setChunk(chunkId("dbmd"), dbmd, error)));
      bool const chnaSet = writer->setChunk(chunkId("chna"), chna, error);
      if (wave && kLibbw64) {
        INFO(
            "the libbw64 backend sets no chna in a Wave container, and says "
            "so");
        CHECK((!chnaSet && !error.empty()));
      } else {
        CHECK((chnaSet));
      }
      CHECK((writer->close(error)));
      // After the close nothing is accepted.
      CHECK((!writer->writeFrames(written.given.data(), 1, error) &&
             !writer->setChunk(chunkId("axml"), axml, error) &&
             !writer->close(error)));

      auto reader = Reader::open(path, error);
      {
        INFO("Open: " << error);
        REQUIRE(reader != nullptr);
      }
      CHECK((reader->channelCount() == channels &&
             reader->sampleRate() == 44100 && reader->bitDepth() == bits));
      CHECK((reader->frameCount() == frames &&
             reader->declaredFrameCount() == frames));
      std::vector<int32_t> const read = ReadAll(*reader, error);
      CHECK_WITH((FirstDifference(read, written.kept) == -1),
                 SelfcheckFormat("sample %ld differs",
                                 FirstDifference(read, written.kept)));
      // The bits below the depth were dropped, not rounded: for a depth below
      // 32 the file differs from what was given.
      CHECK((bits == 32 ? read == written.given : read != written.given));
      // Negative control: the comparison sees one sample off, and sees what was
      // given instead of what was kept.
      std::vector<int32_t> off = written.kept;
      off[1500] ^= 1 << (32 - bits);
      CHECK((FirstDifference(read, off) == 1500));

      std::vector<char> body;
      CHECK((reader->chunk(chunkId("axml"), body) && body == axml));
      CHECK((reader->chunk(chunkId("dbmd"), body) && body == dbmd));
      if (chnaSet) {
        CHECK((reader->chunk(chunkId("chna"), body) && body == chna));
      }
      static_cast<void>(std::remove(path.c_str()));
    }
  }
}

TEST_CASE("AudioFile: the Wave container is a plain RIFF/WAVE file") {
  INFO(std::string("backend ") + kBackend);
  struct Format {
    uint32_t channels;
    uint32_t rate;
    uint32_t bits;
    std::size_t frames;
  };
  for (Format const f : {Format{1, 48000, 24, 700}, Format{2, 44100, 16, 701},
                         Format{6, 96000, 24, 702}, Format{2, 48000, 32, 703},
                         Format{14, 48000, 24, 400}}) {
    INFO(f.channels << " channels, " << f.rate << " Hz, " << f.bits << " bits");
    std::string const path =
        ScratchSupport::ScratchPath("adm_bwf_audio_io_wave.wav");
    std::string error;
    auto writer = Writer::create(path, f.channels, f.rate, f.bits, error,
                                 Writer::Container::Wave);
    REQUIRE(writer != nullptr);
    Written written;
    REQUIRE(
        WriteSamples(*writer, f.channels, f.bits, f.frames, written, error));
    REQUIRE(writer->setChunk(chunkId("axml"), std::vector<char>{'a', 'b', 'c'},
                             error));
    REQUIRE(writer->close(error));

    Bytes const file = ReadBytes(path);
    CHECK(file.size() > 12);
    CHECK(std::string(file.begin(), file.begin() + 4) == "RIFF");
    CHECK(std::string(file.begin() + 8, file.begin() + 12) == "WAVE");
    std::string const problem =
        WaveProblem(file, f.channels, f.rate, f.bits, f.frames);
    CHECK_WITH(problem.empty(), problem);

    // Negative controls: each field of the check fails when its bytes are
    // wrong.
    Bytes bad = file;
    bad[0] = 'B';  // BW64 id
    CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
    bad = file;
    bad[4] ^= 1;  // RIFF size
    CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
    CHECK(
        (!WaveProblem(file, f.channels, f.rate + 1, f.bits, f.frames).empty()));
    CHECK(
        (!WaveProblem(file, f.channels + 1, f.rate, f.bits, f.frames).empty()));
    CHECK((
        !WaveProblem(file, f.channels, f.rate, f.bits == 16 ? 24 : 16, f.frames)
             .empty()));
    CHECK(
        (!WaveProblem(file, f.channels, f.rate, f.bits, f.frames + 1).empty()));
    bad = file;
    bad.push_back(0);  // a stray byte after the last chunk
    CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
    static_cast<void>(std::remove(path.c_str()));
  }
}

TEST_CASE(
    "AudioFile: the Bw64 container is a RIFF, BW64 or RF64 file of WAVE") {
  INFO(std::string("backend ") + kBackend);
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_bw64.wav");
  std::string error;
  auto writer =
      Writer::create(path, 2, 48000, 24, error);  // the default container
  REQUIRE(writer != nullptr);
  Written written;
  REQUIRE(WriteSamples(*writer, 2, 24, 500, written, error));
  REQUIRE(writer->close(error));
  Bytes const file = ReadBytes(path);
  REQUIRE(file.size() > 12);
  std::string const id(file.begin(), file.begin() + 4);
  CHECK((id == "RIFF" || id == "BW64" || id == "RF64"));
  CHECK(std::string(file.begin() + 8, file.begin() + 12) == "WAVE");
  static_cast<void>(std::remove(path.c_str()));
}

TEST_CASE("AudioFile: the writer refuses what the format cannot carry") {
  INFO(std::string("backend ") + kBackend);
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_refuse.wav");
  for (Writer::Container const container :
       {Writer::Container::Bw64, Writer::Container::Wave}) {
    struct Case {
      char const* name;
      uint32_t channels;
      uint32_t rate;
      uint32_t bits;
    };
    for (Case const& c :
         {Case{"no channel", 0, 48000, 24}, Case{"no sample rate", 2, 0, 24},
          Case{"8 bits", 2, 48000, 8}, Case{"20 bits", 2, 48000, 20},
          Case{"64 bits", 2, 48000, 64}, Case{"0 bits", 2, 48000, 0},
          Case{"65536 channels", 65536, 48000, 16},
          Case{"block align above 65535", 20000, 48000, 32},
          Case{"byte rate above 32 bits", 2, 4000000000u, 24}}) {
      INFO(c.name);
      static_cast<void>(std::remove(path.c_str()));
      std::string error;
      CHECK((Writer::create(path, c.channels, c.rate, c.bits, error,
                            container) == nullptr &&
             !error.empty()));
      CHECK((ReadBytes(path).empty()));
    }
    // A path that cannot be created: a folder that does not exist, and a
    // folder.
    std::string error;
    CHECK((Writer::create(ScratchSupport::ScratchPath("no_such_folder/x.wav"),
                          2, 48000, 24, error, container) == nullptr &&
           !error.empty()));
    error.clear();
    CHECK((Writer::create(ScratchSupport::ScratchPath(""), 2, 48000, 24, error,
                          container) == nullptr &&
           !error.empty()));
  }
  // Negative control: the format next to the refused ones is written.
  std::string error;
  auto writer = Writer::create(path, 2, 48000, 24, error);
  CHECK((writer != nullptr && writer->close(error)));
  static_cast<void>(std::remove(path.c_str()));
}

TEST_CASE("AudioFile: the backend built is the one the configure step chose") {
  CHECK(std::string(backendName()) == BW64_AUDIO_EXPECTED_BACKEND);
  CHECK(chunkId("chna") == 0x63686E61u);  // 'c' in the high byte
}

TEST_CASE(
    "AudioFile: libbw64 backend: chunk ids that belong to the container are "
    "refused") {
  if (!kLibbw64) {
    WARN(
        "AudioToolbox backend: AudioToolbox decides which user chunks it "
        "writes; the reserved-id refusal is the libbw64 backend's");
    return;
  }
  std::string const path =
      ScratchSupport::ScratchPath("adm_bwf_audio_io_reserved.wav");
  std::string error;
  auto writer = Writer::create(path, 2, 48000, 24, error);
  REQUIRE(writer != nullptr);
  for (char const* id : {"fmt ", "data", "ds64", "JUNK", "RIFF"}) {
    error.clear();
    char const key[5] = {id[0], id[1], id[2], id[3], 0};
    CHECK((!writer->setChunk(chunkId(key), {1, 2}, error) && !error.empty()));
  }
  // A chna above the 1024 entries libbw64 reserves.
  error.clear();
  CHECK((!writer->setChunk(chunkId("chna"),
                           std::vector<char>(4 + 40 * 1024 + 1, 0), error) &&
         !error.empty()));
  CHECK((writer->setChunk(chunkId("chna"), std::vector<char>(4 + 40 * 1024, 0),
                          error)));
  CHECK((writer->close(error)));
  static_cast<void>(std::remove(path.c_str()));
}

// NOLINTEND(bugprone-chained-comparison)
