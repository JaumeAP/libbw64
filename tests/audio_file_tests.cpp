// Catch2 selfcheck of the audio file layer (include/bw64/audio_file.hpp), the same for every backend (the CMake option
// BW64_AUDIO_BACKEND: AudioToolbox or libbw64): Reader on files written here byte by byte from the WAVE specification (no
// backend writes them), and Writer read back through the reader and, for the Wave container, parsed as bytes. What a backend
// does not do is a WARN or an INFO that says so. The files are written into BW64_AUDIO_TEST_SCRATCH.

#include <catch2/catch.hpp>

#include "bw64/audio_file.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define CHECK_WITH(condition, message) \
  do {                                 \
    INFO(message);                     \
    CHECK(condition);                  \
  } while (0)

namespace {

std::string SelfcheckFormat(char const* format, long value)
{
    char text[128];
    std::snprintf(text, sizeof(text), format, value);
    return text;
}

}  // namespace

namespace ScratchSupport {

std::string ScratchPath(std::string const& name) { return std::string(BW64_AUDIO_TEST_SCRATCH) + "/" + name; }

}  // namespace ScratchSupport

using namespace bw64::audio;

namespace {

using Bytes = std::vector<uint8_t>;

std::string const kBackend = backendName();
bool const kLibbw64 = kBackend == "libbw64";

// ---------------------------------------------------------------------------------------------
// The bytes of a WAVE file
// ---------------------------------------------------------------------------------------------

void PutU16(Bytes &oBytes, uint32_t iValue)
{
    oBytes.push_back(static_cast<uint8_t>(iValue));
    oBytes.push_back(static_cast<uint8_t>(iValue >> 8));
}

void PutU32(Bytes &oBytes, uint32_t iValue)
{
    PutU16(oBytes, iValue);
    PutU16(oBytes, iValue >> 16);
}

void PutId(Bytes &oBytes, char const (&iId)[5]) { oBytes.insert(oBytes.end(), iId, iId + 4); }

// id, size, body, and the pad byte of an odd body.
Bytes Chunk(char const (&iId)[5], Bytes const &iBody)
{
    Bytes chunk;
    PutId(chunk, iId);
    PutU32(chunk, static_cast<uint32_t>(iBody.size()));
    chunk.insert(chunk.end(), iBody.begin(), iBody.end());
    if (iBody.size() % 2 != 0)
    {
        chunk.push_back(0);
    }
    return chunk;
}

// A data chunk whose header declares iDeclared bytes while iBody is all it holds (no pad).
Bytes DataChunk(uint32_t iDeclared, Bytes const &iBody)
{
    Bytes chunk;
    PutId(chunk, "data");
    PutU32(chunk, iDeclared);
    chunk.insert(chunk.end(), iBody.begin(), iBody.end());
    return chunk;
}

// The body of fmt: WAVE_FORMAT_PCM or another tag in 16 bytes, or WAVE_FORMAT_EXTENSIBLE in 40 with iSubTag as the first two
// bytes of the sub-format GUID (1 is PCM, 3 is float).
Bytes Fmt(uint32_t iTag, uint32_t iChannels, uint32_t iRate, uint32_t iBits, bool iExtensible = false, uint32_t iSubTag = 1)
{
    uint32_t const align = iChannels * (iBits / 8);
    Bytes fmt;
    PutU16(fmt, iExtensible ? 0xFFFE : iTag);
    PutU16(fmt, iChannels);
    PutU32(fmt, iRate);
    PutU32(fmt, iRate * align);
    PutU16(fmt, align);
    PutU16(fmt, iBits);
    if (iExtensible)
    {
        PutU16(fmt, 22);
        PutU16(fmt, iBits);   // valid bits
        PutU32(fmt, 0x3F);    // channel mask
        PutU16(fmt, iSubTag); // the GUID: the tag, then 00 00 00 00 10 00 80 00 00 AA 00 38 9B 71
        uint8_t const guid[14] = {0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
        fmt.insert(fmt.end(), guid, guid + 14);
    }
    return fmt;
}

// RIFF, its size (the rest of the file), WAVE and the chunks, each as given.
Bytes Riff(std::vector<Bytes> const &iChunks)
{
    Bytes body;
    PutId(body, "WAVE");
    for (Bytes const &chunk : iChunks)
    {
        body.insert(body.end(), chunk.begin(), chunk.end());
    }
    Bytes file;
    PutId(file, "RIFF");
    PutU32(file, static_cast<uint32_t>(body.size()));
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

// The body of a chna with one entry for each of iTracks tracks (AudioToolbox and libbw64 both want numTracks to be the tracks of the
// file): 4 bytes (numTracks, numUids) and 40 an entry (track index, uid of 12, track ref of 14, pack ref of 11, pad).
Bytes ChnaBody(uint32_t iTracks)
{
    Bytes chna;
    PutU16(chna, iTracks);
    PutU16(chna, iTracks);
    for (uint32_t t = 1; t <= iTracks; ++t)
    {
        PutU16(chna, t);
        for (std::string const &text : {"ATU_0000000" + std::to_string(t), "AT_00010001_0" + std::to_string(t), std::string("AP_00010001")})
        {
            chna.insert(chna.end(), text.begin(), text.end());
        }
        chna.push_back(0);
    }
    return chna;
}

// The samples as the data chunk holds them: iBits / 8 little-endian two's-complement bytes of each.
Bytes Encode(std::vector<int64_t> const &iValues, uint32_t iBits)
{
    Bytes bytes;
    for (int64_t const value : iValues)
    {
        uint32_t const u = static_cast<uint32_t>(value);
        for (uint32_t k = 0; k < iBits / 8; ++k)
        {
            bytes.push_back(static_cast<uint8_t>(u >> (8 * k)));
        }
    }
    return bytes;
}

// A sample value of iBits as the reader hands it back: left-justified in int32_t.
int32_t LeftJustified(int64_t iValue, uint32_t iBits) { return static_cast<int32_t>(iValue * (static_cast<int64_t>(1) << (32 - iBits))); }

bool WriteBytes(std::string const &iPath, Bytes const &iBytes)
{
    std::ofstream file(iPath, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<char const *>(iBytes.data()), static_cast<std::streamsize>(iBytes.size()));
    return static_cast<bool>(file);
}

Bytes ReadBytes(std::string const &iPath)
{
    std::ifstream file(iPath, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// The extremes and a few values in between, for each depth: the lowest, the highest, 0, -1, 1 and others.
std::vector<int64_t> Values(uint32_t iBits)
{
    int64_t const high = (static_cast<int64_t>(1) << (iBits - 1)) - 1;
    int64_t const low = -high - 1;
    int64_t const mid = high / 3 + 5;
    return {low, high, 0, -1, 1, mid, -mid, low + 1, high - 1, 256, -256, 255, -255, 0x7F, -0x80, low / 2};
}

// ---------------------------------------------------------------------------------------------
// Reading what a reader holds
// ---------------------------------------------------------------------------------------------

// Every frame of iReader through readFrames in blocks of 3 (they do not divide the length), then the end. Empty and oWhy
// filled when a read fails or the end does not come.
std::vector<int32_t> ReadAll(Reader &iReader, std::string &oWhy)
{
    std::vector<int32_t> samples;
    std::vector<int32_t> block(3 * iReader.channelCount());
    try
    {
        for (;;)
        {
            std::size_t const n = iReader.readFrames(block.data(), 3);
            if (n == 0)
            {
                break;
            }
            samples.insert(samples.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(n * iReader.channelCount()));
        }
    }
    catch (std::exception const &e)
    {
        oWhy = e.what();
        return {};
    }
    return samples;
}

// The index of the first difference between two sample lists, or -1 when they are the same.
long FirstDifference(std::vector<int32_t> const &iA, std::vector<int32_t> const &iB)
{
    if (iA.size() != iB.size())
    {
        return static_cast<long>(std::min(iA.size(), iB.size()));
    }
    for (std::size_t i = 0; i < iA.size(); ++i)
    {
        if (iA[i] != iB[i])
        {
            return static_cast<long>(i);
        }
    }
    return -1;
}

std::vector<int32_t> Expected(std::vector<int64_t> const &iValues, uint32_t iBits)
{
    std::vector<int32_t> expected;
    for (int64_t const value : iValues)
    {
        expected.push_back(LeftJustified(value, iBits));
    }
    return expected;
}

// ---------------------------------------------------------------------------------------------
// The header of a Wave file, by the specification
// ---------------------------------------------------------------------------------------------

uint32_t Le(Bytes const &iBytes, std::size_t iAt, std::size_t iWidth)
{
    uint32_t value = 0;
    for (std::size_t k = 0; k < iWidth; ++k)
    {
        value |= static_cast<uint32_t>(iBytes[iAt + k]) << (8 * k);
    }
    return value;
}

// What is wrong with iFile as a plain RIFF/WAVE file of iFrames frames, or an empty string: RIFF and WAVE, the RIFF size
// (file size - 8), fmt as PCM or EXTENSIBLE with the PCM sub-format, channels, rate, byte rate, block align, bits, the data
// size, and chunks that follow one another to the last byte.
std::string WaveProblem(Bytes const &iFile, uint32_t iChannels, uint32_t iRate, uint32_t iBits, uint64_t iFrames)
{
    if (iFile.size() < 12 || std::string(iFile.begin(), iFile.begin() + 4) != "RIFF" ||
        std::string(iFile.begin() + 8, iFile.begin() + 12) != "WAVE")
    {
        return "the file does not start with RIFF and WAVE";
    }
    if (Le(iFile, 4, 4) != iFile.size() - 8)
    {
        return "the RIFF size is " + std::to_string(Le(iFile, 4, 4)) + ", not the file size - 8 (" + std::to_string(iFile.size() - 8) + ")";
    }
    uint32_t const align = iChannels * (iBits / 8);
    bool fmt = false;
    bool data = false;
    std::size_t at = 12;
    while (at + 8 <= iFile.size())
    {
        uint32_t const size = Le(iFile, at + 4, 4);
        std::size_t const body = at + 8;
        if (body + size > iFile.size())
        {
            return "a chunk ends after the end of the file";
        }
        std::string const id(iFile.begin() + static_cast<std::ptrdiff_t>(at), iFile.begin() + static_cast<std::ptrdiff_t>(at) + 4);
        if (id == "fmt ")
        {
            fmt = true;
            uint32_t const tag = Le(iFile, body, 2);
            if (tag == 1 ? size != 16 : (tag != 0xFFFE || size != 40 || Le(iFile, body + 24, 2) != 1 || Le(iFile, body + 18, 2) > iBits))
            {
                return "fmt is neither WAVE_FORMAT_PCM nor WAVE_FORMAT_EXTENSIBLE with the PCM sub-format";
            }
            if (Le(iFile, body + 2, 2) != iChannels || Le(iFile, body + 4, 4) != iRate || Le(iFile, body + 8, 4) != iRate * align ||
                Le(iFile, body + 12, 2) != align || Le(iFile, body + 14, 2) != iBits)
            {
                return "fmt holds another channel count, sample rate, byte rate, block align or bit depth";
            }
        }
        else if (id == "data")
        {
            data = true;
            if (size != iFrames * align)
            {
                return "the data size is " + std::to_string(size) + ", not " + std::to_string(iFrames * align);
            }
        }
        at = body + size + (size & 1u);
    }
    if (at != iFile.size())
    {
        return "the chunks do not end at the end of the file";
    }
    return fmt && data ? std::string() : "fmt or data is missing";
}

// ---------------------------------------------------------------------------------------------
// What the writer is given
// ---------------------------------------------------------------------------------------------

// A left-justified sample for frame iFrame, channel iChannel: the extremes, small values and values with the bits below any depth set.
int32_t Sample(std::size_t iFrame, std::size_t iChannel)
{
    std::size_t const i = iFrame * 5 + iChannel;
    switch (i % 8)
    {
    case 0:
        return INT32_MIN;
    case 1:
        return INT32_MAX; // all the low bits set: a depth below 32 drops them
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
int32_t Kept(int32_t iSample, uint32_t iBits)
{
    return static_cast<int32_t>(static_cast<uint32_t>(iSample) & (~static_cast<uint32_t>(0) << (32 - iBits)));
}

struct Written {
    std::vector<int32_t> given; // what writeFrames was given
    std::vector<int32_t> kept;  // what the file must hold
};

// Writes iFrames frames in calls of 1, 333 and the rest (and an empty one) and returns the samples.
bool WriteSamples(Writer &iWriter, uint32_t iChannels, uint32_t iBits, std::size_t iFrames, Written &oWritten,
                  std::string &oError)
{
    for (std::size_t f = 0; f < iFrames; ++f)
    {
        for (uint32_t c = 0; c < iChannels; ++c)
        {
            oWritten.given.push_back(Sample(f, c));
            oWritten.kept.push_back(Kept(Sample(f, c), iBits));
        }
    }
    std::size_t const parts[4] = {1, 333, 0, iFrames - 334};
    std::size_t at = 0;
    for (std::size_t const part : parts)
    {
        if (!iWriter.writeFrames(oWritten.given.data() + at * iChannels, part, oError))
        {
            return false;
        }
        at += part;
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// The reader
// ---------------------------------------------------------------------------------------------

TEST_CASE("AudioFile: reads integer PCM of 16, 24 and 32 bits, bit exact")
{
    INFO(std::string("backend ") + kBackend);
    for (uint32_t const bits : {16u, 24u, 32u})
    {
        INFO("bits " << bits);
        std::vector<int64_t> const values = Values(bits);
        std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_pcm" + std::to_string(bits) + ".wav");
        Bytes const file = Riff({Chunk("fmt ", Fmt(1, 2, 96000, bits)), Chunk("data", Encode(values, bits))});
        REQUIRE(WriteBytes(path, file));

        std::string error;
        auto reader = Reader::open(path, error);
        {
            INFO("Open: " << error);
            REQUIRE(reader != nullptr);
        }
        CHECK((reader->channelCount() == 2 && reader->sampleRate() == 96000 && reader->bitDepth() == bits));
        CHECK((reader->frameCount() == values.size() / 2 && reader->declaredFrameCount() == values.size() / 2));

        // In blocks of 3 frames: the samples are the values left-justified, to the last bit.
        std::vector<int32_t> const read = ReadAll(*reader, error);
        CHECK_WITH((FirstDifference(read, Expected(values, bits)) == -1),
                   SelfcheckFormat("sample %ld differs", FirstDifference(read, Expected(values, bits))));
        // Negative control: a list with one sample changed is a difference.
        std::vector<int32_t> changed = read;
        changed[5] ^= 1 << (32 - bits);
        CHECK((FirstDifference(changed, Expected(values, bits)) == 5));

        // By range, in any order, and the sequential read goes on after the range.
        std::vector<int32_t> block(8 * 2);
        CHECK((reader->readFramesAt(0, 8, block.data(), error)));
        CHECK((std::vector<int32_t>(block.begin(), block.end()) == Expected(values, bits)));
        CHECK((reader->readFramesAt(3, 4, block.data(), error)));
        CHECK((std::vector<int32_t>(block.begin(), block.begin() + 8) == Expected({values.begin() + 6, values.begin() + 14}, bits)));
        CHECK((reader->readFrames(block.data(), 1) == 1 && block[0] == LeftJustified(values[14], bits) &&
               block[1] == LeftJustified(values[15], bits)));
        CHECK((reader->readFrames(block.data(), 1) == 0));
        // The end: an empty range at the end is fine, one frame past it is refused with a message, and the reader is still usable.
        CHECK((reader->readFramesAt(8, 0, block.data(), error)));
        error.clear();
        CHECK((!reader->readFramesAt(7, 2, block.data(), error) && error.find("outside") != std::string::npos));
        CHECK((!reader->readFramesAt(9, 0, block.data(), error)));
        CHECK((reader->readFramesAt(7, 1, block.data(), error) && block[0] == LeftJustified(values[14], bits)));
        std::remove(path.c_str());
    }
}

TEST_CASE("AudioFile: reads WAVE_FORMAT_EXTENSIBLE with the PCM sub-format")
{
    INFO(std::string("backend ") + kBackend);
    for (uint32_t const bits : {16u, 24u, 32u})
    {
        std::vector<int64_t> const values =
            Values(bits); // 16 values: 8 frames of 2, or 4 frames of 4... as 6 channels: 2 frames and 4 values over
        std::vector<int64_t> six(values.begin(), values.begin() + 12);
        std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_ext" + std::to_string(bits) + ".wav");
        REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 6, 48000, bits, true)), Chunk("data", Encode(six, bits))})));
        std::string error;
        auto reader = Reader::open(path, error);
        {
            INFO("Open: " << error);
            REQUIRE(reader != nullptr);
        }
        CHECK((reader->channelCount() == 6 && reader->sampleRate() == 48000 && reader->bitDepth() == bits && reader->frameCount() == 2));
        std::vector<int32_t> const read = ReadAll(*reader, error);
        CHECK((FirstDifference(read, Expected(six, bits)) == -1));
        std::remove(path.c_str());
    }
}

TEST_CASE("AudioFile: refuses what is not integer PCM, or not a WAVE file")
{
    INFO(std::string("backend ") + kBackend);
    std::string error;
    std::vector<int64_t> const values = {1, 2, 3, 4};
    struct Case {
        char const *name;
        Bytes file;
    };
    std::vector<Case> const cases = {
        {"float 32", Riff({Chunk("fmt ", Fmt(3, 2, 48000, 32)), Chunk("data", Encode(values, 32))})},
        {"float in EXTENSIBLE", Riff({Chunk("fmt ", Fmt(1, 2, 48000, 32, true, 3)), Chunk("data", Encode(values, 32))})},
        {"A-law", Riff({Chunk("fmt ", Fmt(6, 2, 8000, 8)), Chunk("data", Bytes{1, 2, 3, 4})})},
        {"PCM of 8 bits", Riff({Chunk("fmt ", Fmt(1, 2, 8000, 8)), Chunk("data", Bytes{1, 2, 3, 4})})},
        {"no fmt chunk", Riff({Chunk("data", Encode(values, 24))})},
        {"not a WAVE file", Bytes{'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd', '!', '!', '!', '!', '!'}},
        {"empty file", Bytes{}},
    };
    for (Case const &c : cases)
    {
        INFO(c.name);
        std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_refused.wav");
        REQUIRE(WriteBytes(path, c.file));
        error.clear();
        CHECK((Reader::open(path, error) == nullptr && !error.empty()));
        std::remove(path.c_str());
    }
    // No data chunk: libbw64 refuses the file, AudioToolbox opens it as an audio of no frames; either way there is no audio.
    {
        std::string const noData = ScratchSupport::ScratchPath("adm_bwf_audio_io_nodata.wav");
        REQUIRE(WriteBytes(noData, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24))})));
        auto reader = Reader::open(noData, error);
        CHECK((reader == nullptr ? !error.empty() : reader->frameCount() == 0));
        std::remove(noData.c_str());
    }
    // Negative control: the PCM case that differs from "float 32" in its tag only is read.
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_refused.wav");
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 32)), Chunk("data", Encode(values, 32))})));
    CHECK((Reader::open(path, error) != nullptr));
    std::remove(path.c_str());
    // A file that is not there.
    CHECK((Reader::open(ScratchSupport::ScratchPath("adm_bwf_audio_io_missing.wav"), error) == nullptr && !error.empty()));
}

TEST_CASE("AudioFile: a data chunk shorter than it declares")
{
    INFO(std::string("backend ") + kBackend);
    // 24 bits, 2 channels: 6 bytes a frame. The header declares 100 frames; the file holds 60 and two bytes of a 61st.
    std::vector<int64_t> values;
    for (int i = 0; i < 120; ++i)
    {
        values.push_back(i % 2 == 0 ? 8388607 - i : -8388608 + i);
    }
    Bytes body = Encode(values, 24);
    body.push_back(0x11);
    body.push_back(0x22);
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_cut.wav");
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)), DataChunk(100 * 6, body)})));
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
    std::remove(path.c_str());

    // Negative control: the same audio in a whole file is not shorter than it declares.
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)), Chunk("data", Encode(values, 24))})));
    auto whole = Reader::open(path, error);
    REQUIRE(whole != nullptr);
    CHECK((whole->frameCount() == 60 && whole->declaredFrameCount() == 60 && !(whole->frameCount() < whole->declaredFrameCount())));
    std::remove(path.c_str());
}

TEST_CASE("AudioFile: chunks before and after the data, present and absent")
{
    INFO(std::string("backend ") + kBackend);
    // 24 bits, mono, 3 frames: a data chunk of 9 bytes, odd, so a pad byte follows it before axml.
    std::vector<int64_t> const values = {8388607, -8388608, 5};
    Bytes const chna = ChnaBody(1);
    Bytes const axml = {'<', 'a', 'd', 'm', '/', '>', '\n'}; // odd: 7 bytes
    Bytes const dbmd = {1, 2, 3, 4, 5, 6, 7, 8};
    Bytes const empty = {};
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_chunks.wav");
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 1, 48000, 24)), Chunk("chna", chna), Chunk("data", Encode(values, 24)),
                                   Chunk("axml", axml), Chunk("dbmd", dbmd), Chunk("zero", empty)})));
    std::string error;
    auto reader = Reader::open(path, error);
    {
        INFO("Open: " << error);
        REQUIRE(reader != nullptr);
    }
    CHECK((reader->frameCount() == 3));
    std::vector<char> body;
    CHECK((reader->chunk(chunkId("chna"), body) && body == std::vector<char>(chna.begin(), chna.end())));
    CHECK((reader->chunk(chunkId("axml"), body) && body == std::vector<char>(axml.begin(), axml.end())));
    CHECK((reader->chunk(chunkId("dbmd"), body) && body == std::vector<char>(dbmd.begin(), dbmd.end())));
    CHECK((reader->chunk(chunkId("zero"), body) && body.empty()));
    // Absent: an id the file does not have, and the one that is there under another case.
    CHECK((!reader->chunk(chunkId("zzzz"), body)));
    CHECK((!reader->chunk(chunkId("AXML"), body)));
    // The audio before and after them is untouched.
    CHECK((FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
    std::remove(path.c_str());

    // Negative control: a file without chunks has none of them.
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 1, 48000, 24)), Chunk("data", Encode(values, 24))})));
    auto plain = Reader::open(path, error);
    REQUIRE(plain != nullptr);
    CHECK((!plain->chunk(chunkId("chna"), body) && !plain->chunk(chunkId("axml"), body)));
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------------------------
// The writer
// ---------------------------------------------------------------------------------------------

TEST_CASE("AudioFile: writer round trip, bit exact, in both containers")
{
    INFO(std::string("backend ") + kBackend);
    std::size_t const frames = 1000;
    uint32_t const channels = 3;
    for (Writer::Container const container : {Writer::Container::Bw64, Writer::Container::Wave})
    {
        bool const wave = container == Writer::Container::Wave;
        for (uint32_t const bits : {16u, 24u, 32u})
        {
            INFO((wave ? "Wave" : "Bw64") << " " << bits << " bits");
            std::string const path = ScratchSupport::ScratchPath(std::string("adm_bwf_audio_io_rt_") + (wave ? "wave" : "bw64") +
                                                                   std::to_string(bits) + ".wav");
            std::string error;
            auto writer = Writer::create(path, channels, 44100, bits, error, container);
            REQUIRE(writer != nullptr);
            Written written;
            REQUIRE(WriteSamples(*writer, channels, bits, frames, written, error));
            CHECK((writer->framesWritten() == frames));

            std::vector<char> const axml = {'<', 'x', '>', 'o', 'd', 'd', '!'}; // odd
            std::vector<char> const dbmd = {9, 8, 7, 6};
            Bytes const chnaBytes = ChnaBody(channels);
            std::vector<char> const chna(chnaBytes.begin(), chnaBytes.end());
            CHECK((writer->setChunk(chunkId("axml"), {'o', 'l', 'd'}, error)));
            CHECK((writer->setChunk(chunkId("axml"), axml, error))); // the second call replaces the first
            CHECK((writer->setChunk(chunkId("dbmd"), dbmd, error)));
            bool const chnaSet = writer->setChunk(chunkId("chna"), chna, error);
            if (wave && kLibbw64)
            {
                INFO("the libbw64 backend sets no chna in a Wave container, and says so");
                CHECK((!chnaSet && !error.empty()));
            }
            else
            {
                CHECK((chnaSet));
            }
            CHECK((writer->close(error)));
            // After the close nothing is accepted.
            CHECK((!writer->writeFrames(written.given.data(), 1, error) && !writer->setChunk(chunkId("axml"), axml, error) &&
                   !writer->close(error)));

            auto reader = Reader::open(path, error);
            {
                INFO("Open: " << error);
                REQUIRE(reader != nullptr);
            }
            CHECK((reader->channelCount() == channels && reader->sampleRate() == 44100 && reader->bitDepth() == bits));
            CHECK((reader->frameCount() == frames && reader->declaredFrameCount() == frames));
            std::vector<int32_t> const read = ReadAll(*reader, error);
            CHECK_WITH((FirstDifference(read, written.kept) == -1),
                       SelfcheckFormat("sample %ld differs", FirstDifference(read, written.kept)));
            // The bits below the depth were dropped, not rounded: for a depth below 32 the file differs from what was given.
            CHECK((bits == 32 ? read == written.given : read != written.given));
            // Negative control: the comparison sees one sample off, and sees what was given instead of what was kept.
            std::vector<int32_t> off = written.kept;
            off[1500] ^= 1 << (32 - bits);
            CHECK((FirstDifference(read, off) == 1500));

            std::vector<char> body;
            CHECK((reader->chunk(chunkId("axml"), body) && body == axml));
            CHECK((reader->chunk(chunkId("dbmd"), body) && body == dbmd));
            if (chnaSet)
            {
                CHECK((reader->chunk(chunkId("chna"), body) && body == chna));
            }
            std::remove(path.c_str());
        }
    }
}

TEST_CASE("AudioFile: the Wave container is a plain RIFF/WAVE file")
{
    INFO(std::string("backend ") + kBackend);
    struct Format {
        uint32_t channels;
        uint32_t rate;
        uint32_t bits;
        std::size_t frames;
    };
    for (Format const f : {Format{1, 48000, 24, 700}, Format{2, 44100, 16, 701}, Format{6, 96000, 24, 702}, Format{2, 48000, 32, 703},
                           Format{14, 48000, 24, 400}})
    {
        INFO(f.channels << " channels, " << f.rate << " Hz, " << f.bits << " bits");
        std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_wave.wav");
        std::string error;
        auto writer = Writer::create(path, f.channels, f.rate, f.bits, error, Writer::Container::Wave);
        REQUIRE(writer != nullptr);
        Written written;
        REQUIRE(WriteSamples(*writer, f.channels, f.bits, f.frames, written, error));
        REQUIRE(writer->setChunk(chunkId("axml"), std::vector<char>{'a', 'b', 'c'}, error));
        REQUIRE(writer->close(error));

        Bytes const file = ReadBytes(path);
        CHECK(file.size() > 12);
        CHECK(std::string(file.begin(), file.begin() + 4) == "RIFF");
        CHECK(std::string(file.begin() + 8, file.begin() + 12) == "WAVE");
        std::string const problem = WaveProblem(file, f.channels, f.rate, f.bits, f.frames);
        CHECK_WITH(problem.empty(), problem);

        // Negative controls: each field of the check fails when its bytes are wrong.
        Bytes bad = file;
        bad[0] = 'B'; // BW64 id
        CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
        bad = file;
        bad[4] ^= 1; // RIFF size
        CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
        CHECK((!WaveProblem(file, f.channels, f.rate + 1, f.bits, f.frames).empty()));
        CHECK((!WaveProblem(file, f.channels + 1, f.rate, f.bits, f.frames).empty()));
        CHECK((!WaveProblem(file, f.channels, f.rate, f.bits == 16 ? 24 : 16, f.frames).empty()));
        CHECK((!WaveProblem(file, f.channels, f.rate, f.bits, f.frames + 1).empty()));
        bad = file;
        bad.push_back(0); // a stray byte after the last chunk
        CHECK((!WaveProblem(bad, f.channels, f.rate, f.bits, f.frames).empty()));
        std::remove(path.c_str());
    }
}

TEST_CASE("AudioFile: the Bw64 container is a RIFF, BW64 or RF64 file of WAVE")
{
    INFO(std::string("backend ") + kBackend);
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_bw64.wav");
    std::string error;
    auto writer = Writer::create(path, 2, 48000, 24, error); // the default container
    REQUIRE(writer != nullptr);
    Written written;
    REQUIRE(WriteSamples(*writer, 2, 24, 500, written, error));
    REQUIRE(writer->close(error));
    Bytes const file = ReadBytes(path);
    REQUIRE(file.size() > 12);
    std::string const id(file.begin(), file.begin() + 4);
    CHECK((id == "RIFF" || id == "BW64" || id == "RF64"));
    CHECK(std::string(file.begin() + 8, file.begin() + 12) == "WAVE");
    std::remove(path.c_str());
}

TEST_CASE("AudioFile: the writer refuses what the format cannot carry")
{
    INFO(std::string("backend ") + kBackend);
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_refuse.wav");
    for (Writer::Container const container : {Writer::Container::Bw64, Writer::Container::Wave})
    {
        struct Case {
            char const *name;
            uint32_t channels;
            uint32_t rate;
            uint32_t bits;
        };
        for (Case const &c : {Case{"no channel", 0, 48000, 24}, Case{"no sample rate", 2, 0, 24}, Case{"8 bits", 2, 48000, 8},
                              Case{"20 bits", 2, 48000, 20}, Case{"64 bits", 2, 48000, 64}, Case{"0 bits", 2, 48000, 0},
                              Case{"65536 channels", 65536, 48000, 16}, Case{"block align above 65535", 20000, 48000, 32},
                              Case{"byte rate above 32 bits", 2, 4000000000u, 24}})
        {
            INFO(c.name);
            std::remove(path.c_str());
            std::string error;
            CHECK((Writer::create(path, c.channels, c.rate, c.bits, error, container) == nullptr && !error.empty()));
            CHECK((ReadBytes(path).empty()));
        }
        // A path that cannot be created: a folder that does not exist, and a folder.
        std::string error;
        CHECK(
            (Writer::create(ScratchSupport::ScratchPath("no_such_folder/x.wav"), 2, 48000, 24, error, container) == nullptr &&
             !error.empty()));
        error.clear();
        CHECK((Writer::create(ScratchSupport::ScratchPath(""), 2, 48000, 24, error, container) == nullptr && !error.empty()));
    }
    // Negative control: the format next to the refused ones is written.
    std::string error;
    auto writer = Writer::create(path, 2, 48000, 24, error);
    CHECK((writer != nullptr && writer->close(error)));
    std::remove(path.c_str());
}

// ---------------------------------------------------------------------------------------------
// Broadcast Wave (EBU Tech 3285)
// ---------------------------------------------------------------------------------------------

namespace {

// What is wrong with the bext chunk of iFile, or an empty string: the chunks before the data are walked by their 32-bit
// sizes; bext must be there once, before data, of 602 bytes (Tech 3285: 256 + 32 + 32 + 10 + 8 + 4 + 4 + 2 + 64 + 10 + 180,
// no coding history) and with every field zero except Version (bytes 346 and 347), which is 1.
std::string BextProblem(Bytes const &iFile)
{
    std::size_t at = 12;
    int found = 0;
    while (at + 8 <= iFile.size())
    {
        std::string const id(iFile.begin() + static_cast<std::ptrdiff_t>(at), iFile.begin() + static_cast<std::ptrdiff_t>(at) + 4);
        uint32_t const size = Le(iFile, at + 4, 4);
        if (id == "data")
        {
            return found == 1 ? std::string() : "bext is " + std::to_string(found) + " times before data";
        }
        if (id == "bext")
        {
            ++found;
            if (size != 602 || at + 8 + 602 > iFile.size())
            {
                return "bext is " + std::to_string(size) + " bytes, not 602";
            }
            for (std::size_t k = 0; k < 602; ++k)
            {
                uint8_t const expected = k == 346 ? 1 : 0;
                if (iFile[at + 8 + k] != expected)
                {
                    return "bext byte " + std::to_string(k) + " is " + std::to_string(iFile[at + 8 + k]) + ", not " + std::to_string(expected);
                }
            }
        }
        at += 8 + size + (size & 1u);
    }
    return "no data chunk";
}

}  // namespace

TEST_CASE("AudioFile: every file written is Broadcast Wave: a zero bext of 602 bytes before the data, both containers")
{
    INFO(std::string("backend ") + kBackend);
    for (Writer::Container const container : {Writer::Container::Bw64, Writer::Container::Wave})
    {
        for (uint32_t const bits : {16u, 24u, 32u})
        {
            INFO("container " << (container == Writer::Container::Wave ? "Wave" : "Bw64") << ", " << bits << " bits");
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
            CHECK((reader->chunk(chunkId("bext"), body) && body.size() == 602 && body[346] == 1));
            CHECK((FirstDifference(ReadAll(*reader, error), written.kept) == -1));
            // Negative control: the check sees a changed field, a missing chunk and a wrong size.
            Bytes bad = file;
            for (std::size_t at = 12; at + 8 < bad.size(); at += 8 + Le(bad, at + 4, 4) + (Le(bad, at + 4, 4) & 1u))
            {
                if (std::string(bad.begin() + static_cast<std::ptrdiff_t>(at), bad.begin() + static_cast<std::ptrdiff_t>(at) + 4) == "bext")
                {
                    Bytes changed = bad;
                    changed[at + 8 + 100] = 1; // inside Description
                    CHECK((!BextProblem(changed).empty()));
                    changed = bad;
                    changed[at + 8 + 346] = 0; // Version
                    CHECK((!BextProblem(changed).empty()));
                    changed = bad;
                    changed[at] = 'x'; // the id: no bext
                    CHECK((!BextProblem(changed).empty()));
                    changed = bad;
                    changed[at + 4] = 0x58; // size 600
                    CHECK((!BextProblem(changed).empty()));
                    break;
                }
            }
            // The caller cannot set it.
            error.clear();
            auto second = Writer::create(path, 2, 48000, bits, error, container);
            REQUIRE(second != nullptr);
            CHECK((!second->setChunk(chunkId("bext"), std::vector<char>(602, 0), error) && !error.empty()));
            CHECK((second->close(error)));
            CHECK((BextProblem(ReadBytes(path)).empty()));
            std::remove(path.c_str());
        }
    }
}

TEST_CASE("AudioFile: a file with a bext chunk of non-zero fields, with a coding history, or with none is read bit exact")
{
    INFO(std::string("backend ") + kBackend);
    std::vector<int64_t> const values = {8388607, -8388608, 5, -5, 0, 77};
    Bytes bext(602, 0);
    for (std::size_t k = 0; k < 602; ++k)
    {
        bext[k] = static_cast<uint8_t>(1 + k % 251); // every field set
    }
    bext[346] = 2; // Version 2
    bext[347] = 0;
    std::string const history = "A=PCM,F=48000,W=24,M=stereo,T=test\r\n";
    Bytes withHistory = bext;
    withHistory.insert(withHistory.end(), history.begin(), history.end()); // 602 + 36: even
    std::string const path = ScratchSupport::ScratchPath("adm_bext_read.wav");
    for (Bytes const &body : {bext, withHistory})
    {
        REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)), Chunk("bext", body), Chunk("data", Encode(values, 24))})));
        std::string error;
        auto reader = Reader::open(path, error);
        {
            INFO("Open: " << error);
            REQUIRE(reader != nullptr);
        }
        CHECK((reader->frameCount() == 3 && FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
        std::vector<char> got;
        CHECK((reader->chunk(chunkId("bext"), got) && got == std::vector<char>(body.begin(), body.end())));
    }
    // No bext at all (a WAV that is not Broadcast Wave) is read as before.
    REQUIRE(WriteBytes(path, Riff({Chunk("fmt ", Fmt(1, 2, 48000, 24)), Chunk("data", Encode(values, 24))})));
    std::string error;
    auto reader = Reader::open(path, error);
    REQUIRE(reader != nullptr);
    std::vector<char> got;
    CHECK((!reader->chunk(chunkId("bext"), got) && FirstDifference(ReadAll(*reader, error), Expected(values, 24)) == -1));
    std::remove(path.c_str());
}

TEST_CASE("AudioFile: the backend built is the one the configure step chose")
{
    CHECK(std::string(backendName()) == BW64_AUDIO_EXPECTED_BACKEND);
    CHECK(chunkId("chna") == 0x63686E61u); // 'c' in the high byte
}

TEST_CASE("AudioFile: libbw64 backend: chunk ids that belong to the container are refused")
{
    if (!kLibbw64)
    {
        WARN("AudioToolbox backend: AudioToolbox decides which user chunks it writes; the reserved-id refusal is the libbw64 backend's");
        return;
    }
    std::string const path = ScratchSupport::ScratchPath("adm_bwf_audio_io_reserved.wav");
    std::string error;
    auto writer = Writer::create(path, 2, 48000, 24, error);
    REQUIRE(writer != nullptr);
    for (char const *id : {"fmt ", "data", "ds64", "JUNK", "RIFF"})
    {
        error.clear();
        char key[5] = {id[0], id[1], id[2], id[3], 0};
        CHECK((!writer->setChunk(chunkId(key), {1, 2}, error) && !error.empty()));
    }
    // A chna above the 1024 entries libbw64 reserves.
    error.clear();
    CHECK((!writer->setChunk(chunkId("chna"), std::vector<char>(4 + 40 * 1024 + 1, 0), error) && !error.empty()));
    CHECK((writer->setChunk(chunkId("chna"), std::vector<char>(4 + 40 * 1024, 0), error)));
    CHECK((writer->close(error)));
    std::remove(path.c_str());
}
