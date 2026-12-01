#include <catch2/catch.hpp>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>
#include "bw64/bw64.hpp"

using namespace bw64;

namespace {
  // the fmt chunk payload of an extensible file: 16 bytes + cbSize + 22
  std::string extensibleFmt(uint16_t subFormat) {
    std::stringstream stream;
    auto extra = std::make_shared<ExtraData>(
        32, 0, subFormat,
        std::string("\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71",
                    14));
    FormatInfoChunk fmt(1, 48000, 32, extra, 0xfffe);
    fmt.write(stream);
    return stream.str();
  }

  // minimal RIFF file with one extensible fmt chunk and mono 32 bit samples
  void writeExtensibleFile(const char* path, uint16_t subFormat,
                           const std::vector<float>& samples) {
    const std::string fmt = extensibleFmt(subFormat);
    std::ofstream out(path, std::ios::binary);
    auto put32 = [&out](uint32_t v) {
      out.write(reinterpret_cast<const char*>(&v), 4);
    };
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 4);
    out.write("RIFF", 4);
    put32(4 + 8 + static_cast<uint32_t>(fmt.size()) + 8 + dataBytes);
    out.write("WAVEfmt ", 8);
    put32(static_cast<uint32_t>(fmt.size()));
    out.write(fmt.data(), fmt.size());
    out.write("data", 4);
    put32(dataBytes);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
  }
}  // namespace

TEST_CASE("float32_utils_round_trip_keeps_values_outside_unit_range") {
  const std::vector<double> in = {0.0, 0.5, -0.5, 1.0, -1.0, 2.5, -3.25, 1e-7};
  std::vector<char> bytes(in.size() * 4);
  utils::encodeFloat32Samples(in.data(), bytes.data(), in.size());
  std::vector<double> out(in.size());
  utils::decodeFloat32Samples(bytes.data(), out.data(), in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    REQUIRE(out[i] == static_cast<double>(static_cast<float>(in[i])));
  }
}

TEST_CASE("float32_utils_byte_layout_is_ieee_little_endian") {
  const float in = 1.0f;
  char bytes[4];
  utils::encodeFloat32Samples(&in, bytes, 1);
  REQUIRE(static_cast<unsigned char>(bytes[0]) == 0x00);
  REQUIRE(static_cast<unsigned char>(bytes[1]) == 0x00);
  REQUIRE(static_cast<unsigned char>(bytes[2]) == 0x80);
  REQUIRE(static_cast<unsigned char>(bytes[3]) == 0x3f);
}

TEST_CASE("float32_format_info_chunk") {
  FormatInfoChunk fmt(2, 96000, 32, nullptr, 3);
  REQUIRE(fmt.formatTag() == 3u);
  REQUIRE(fmt.isFloat());
  REQUIRE(fmt.blockAlignment() == 8u);
  REQUIRE(fmt.bytesPerSecond() == 96000u * 8u);
  REQUIRE_FALSE(FormatInfoChunk(2, 96000, 32).isFloat());
}

TEST_CASE("float32_format_info_chunk_needs_32_bits") {
  REQUIRE_THROWS_AS(FormatInfoChunk(1, 48000, 24, nullptr, 3),
                    std::runtime_error);
  REQUIRE_THROWS_AS(FormatInfoChunk(1, 48000, 16, nullptr, 3),
                    std::runtime_error);
}

TEST_CASE("float32_write_and_read_riff") {
  const char* path = "float32_riff.wav";
  const std::vector<float> in = {0.0f,  0.25f, -0.25f, 1.0f,
                                 -1.0f, 4.0f,  -8.5f,  1e-6f};
  {
    auto writer = writeFile(path, 2, 96000, 32, nullptr, nullptr, 3);
    REQUIRE(writer->isFloat());
    REQUIRE(writer->formatTag() == 3u);
    writer->write(in.data(), in.size() / 2);
    writer->close();
  }
  auto reader = readFile(path);
  REQUIRE(reader->fileFormat() == utils::fourCC("RIFF"));
  REQUIRE(reader->formatTag() == 3u);
  REQUIRE(reader->isFloat());
  REQUIRE(reader->bitDepth() == 32u);
  REQUIRE(reader->sampleRate() == 96000u);
  REQUIRE(reader->channels() == 2u);
  REQUIRE(reader->numberOfFrames() == in.size() / 2);
  std::vector<float> out(in.size());
  REQUIRE(reader->read(out.data(), in.size() / 2) == in.size() / 2);
  REQUIRE(out == in);
  reader->close();
  std::remove(path);
}

TEST_CASE("float32_write_and_read_with_double_buffers") {
  const char* path = "float32_double.wav";
  const std::vector<double> in = {0.5, -2.0, 3.0, -0.125};
  {
    auto writer = writeFile(path, 1, 48000, 32, nullptr, nullptr, 3);
    writer->write(in.data(), in.size());
    writer->close();
  }
  auto reader = readFile(path);
  std::vector<double> out(in.size());
  reader->read(out.data(), in.size());
  REQUIRE(out == in);
  reader->close();
  std::remove(path);
}

TEST_CASE("float32_writer_with_chunk_list_constructor") {
  const char* path = "float32_ctor.wav";
  const std::vector<float> in = {0.1f, -0.2f, 0.3f};
  {
    Bw64Writer writer(path, 1, 48000, 32, {}, 3);
    writer.write(in.data(), in.size());
    writer.close();
  }
  auto reader = readFile(path);
  REQUIRE(reader->isFloat());
  std::vector<float> out(in.size());
  reader->read(out.data(), in.size());
  REQUIRE(out == in);
  reader->close();
  std::remove(path);
}

TEST_CASE("float32_writer_refuses_other_format_tags") {
  REQUIRE_THROWS_AS(Bw64Writer("float32_bad.wav", 1, 48000, 32, {}, 2),
                    std::runtime_error);
  REQUIRE_THROWS_AS(
      writeFile("float32_bad.wav", 1, 48000, 24, nullptr, nullptr, 3),
      std::runtime_error);
  std::remove("float32_bad.wav");
}

TEST_CASE("float32_extensible_subformat_3_is_read_as_float") {
  const char* path = "float32_extensible.wav";
  const std::vector<float> in = {0.5f, -4.0f, 2.0f};
  writeExtensibleFile(path, 3, in);
  auto reader = readFile(path);
  REQUIRE(reader->formatTag() == 0xfffeu);
  REQUIRE(reader->isFloat());
  std::vector<float> out(in.size());
  reader->read(out.data(), in.size());
  REQUIRE(out == in);
  reader->close();
  std::remove(path);
}

TEST_CASE("float32_extensible_subformat_1_stays_integer") {
  const char* path = "int32_extensible.wav";
  writeExtensibleFile(path, 1, {0.0f});
  auto reader = readFile(path);
  REQUIRE_FALSE(reader->isFloat());
  reader->close();
  std::remove(path);
}

TEST_CASE("float32_extensible_other_subformat_is_refused") {
  const char* path = "other_extensible.wav";
  writeExtensibleFile(path, 2, {0.0f});
  REQUIRE_THROWS_AS(Bw64Reader(path), std::runtime_error);
  std::remove(path);
}
