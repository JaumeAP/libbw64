// The AudioToolbox backend of bw64/audio_file.hpp
// (BW64_AUDIO_BACKEND=AUDIOTOOLBOX, the AUTO choice on Apple).

#include "audio_file_internal.hpp"

#include "bw64/audio_file.hpp"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudioTypes/CoreAudioBaseTypes.h>
#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFURL.h>
#include <MacTypes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <ios>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace bw64 {
  namespace audio {

    namespace {

      std::string statusText(OSStatus status) {
        return "AudioToolbox status " +
               std::to_string(static_cast<int>(status));
      }

      // The URL of a path, owned by the caller; null when the path cannot be
      // one.
      CFURLRef urlOf(std::string const& path) {
        return CFURLCreateFromFileSystemRepresentation(
            nullptr, reinterpret_cast<UInt8 const*>(path.data()),
            static_cast<CFIndex>(path.size()), false);
      }

      bool supportedBitDepth(uint32_t bits) {
        return bits == 16 || bits == 24 || bits == 32;
      }

      // The ASBD of packed little-endian signed integer PCM.
      // The three counts are distinct and the order is fixed by the callers.
      // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
      AudioStreamBasicDescription pcmFormat(uint32_t channels,
                                            uint32_t sampleRate,
                                            uint32_t bitDepth) {
        AudioStreamBasicDescription format = {};
        format.mSampleRate = sampleRate;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags =
            kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        format.mBitsPerChannel = bitDepth;
        format.mChannelsPerFrame = channels;
        format.mBytesPerFrame = channels * (bitDepth / 8);
        format.mFramesPerPacket = 1;
        format.mBytesPerPacket = format.mBytesPerFrame;
        return format;
      }

      // count left-justified samples as the file's little-endian packed bytes
      // of width each. Mirrors detail::unpack, whose parameter order is fixed.
      // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
      void pack(int32_t const* samples, std::size_t count, uint32_t width,
                uint8_t* bytes) {
        for (std::size_t i = 0; i < count; ++i) {
          uint32_t const value = static_cast<uint32_t>(samples[i]);
          for (uint32_t k = 0; k < width; ++k) {
            *bytes++ = static_cast<uint8_t>(value >> (32 - 8 * width + 8 * k));
          }
        }
      }

      uint32_t leU32(unsigned char const* bytes) {
        return static_cast<uint32_t>(bytes[0]) |
               (static_cast<uint32_t>(bytes[1]) << 8) |
               (static_cast<uint32_t>(bytes[2]) << 16) |
               (static_cast<uint32_t>(bytes[3]) << 24);
      }

      // The size the data chunk of the file at path declares (its 32-bit size,
      // or the 64-bit one of ds64 when that is 0xFFFFFFFF), read from the chunk
      // headers: AudioToolbox clamps the frame count to the bytes on disk, so a
      // cut file looks whole through it. False when the headers cannot be
      // walked to a data chunk.
      bool declaredDataBytes(std::string const& path, uint64_t& bytes) {
        std::ifstream file(path, std::ios::binary);
        unsigned char header[12];
        if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) {
          return false;
        }
        uint64_t ds64Data = 0;
        for (;;) {
          unsigned char chunk[8];
          if (!file.read(reinterpret_cast<char*>(chunk), sizeof(chunk))) {
            return false;
          }
          uint32_t const size = leU32(chunk + 4);
          if (std::memcmp(chunk, "data", 4) == 0) {
            bytes = size == 0xFFFFFFFFu ? ds64Data : size;
            return size != 0xFFFFFFFFu || ds64Data != 0;
          }
          if (size == 0xFFFFFFFFu) {
            return false;  // only the data chunk may take its size from ds64
          }
          if (std::memcmp(chunk, "ds64", 4) == 0 && size >= 16) {
            unsigned char body[16];
            if (!file.read(reinterpret_cast<char*>(body), sizeof(body))) {
              return false;
            }
            ds64Data = static_cast<uint64_t>(leU32(body + 8)) |
                       (static_cast<uint64_t>(leU32(body + 12)) << 32);
            file.seekg(static_cast<std::streamoff>(size - 16) + (size & 1),
                       std::ios::cur);
          } else {
            file.seekg(static_cast<std::streamoff>(size) + (size & 1),
                       std::ios::cur);
          }
        }
      }

    }  // namespace

    char const* backendName() { return "AudioToolbox"; }

    // ---------------------------------------------------------------------------------------------
    // Reader
    // ---------------------------------------------------------------------------------------------

    struct Reader::File {
      // A plain handle holder: the destructor closes it, nothing else touches
      // an invariant.
      // NOLINTNEXTLINE(misc-non-private-member-variables-in-classes)
      AudioFileID id = nullptr;
      ~File() {
        if (id != nullptr) {
          AudioFileClose(id);
        }
      }
    };

    Reader::~Reader() = default;

    std::unique_ptr<Reader> Reader::open(std::string const& path,
                                         std::string& error) {
      CFURLRef const url = urlOf(path);
      if (url == nullptr) {
        error = path + ": not a path";
        return nullptr;
      }
      std::unique_ptr<Reader> reader(new Reader());
      reader->file_.reset(new File());
      OSStatus const status = AudioFileOpenURL(url, kAudioFileReadPermission, 0,
                                               &reader->file_->id);
      CFRelease(url);
      if (status != noErr) {
        error = path + ": cannot be opened as an audio file (" +
                statusText(status) + ")";
        return nullptr;
      }
      AudioStreamBasicDescription format = {};
      UInt32 size = sizeof(format);
      OSStatus const formatStatus = AudioFileGetProperty(
          reader->file_->id, kAudioFilePropertyDataFormat, &size, &format);
      UInt64 packets = 0;
      UInt32 packetsSize = sizeof(packets);
      OSStatus const packetStatus = AudioFileGetProperty(
          reader->file_->id, kAudioFilePropertyAudioDataPacketCount,
          &packetsSize, &packets);
      if (formatStatus != noErr || packetStatus != noErr) {
        error =
            path + ": the audio format cannot be read (" +
            statusText(formatStatus != noErr ? formatStatus : packetStatus) +
            ")";
        return nullptr;
      }
      bool const integer =
          format.mFormatID == kAudioFormatLinearPCM &&
          (format.mFormatFlags & kAudioFormatFlagIsSignedInteger) != 0 &&
          (format.mFormatFlags &
           (kAudioFormatFlagIsFloat | kAudioFormatFlagIsBigEndian)) == 0;
      if (!integer || !supportedBitDepth(format.mBitsPerChannel) ||
          format.mFramesPerPacket != 1 || format.mChannelsPerFrame == 0 ||
          format.mBytesPerFrame !=
              format.mChannelsPerFrame * (format.mBitsPerChannel / 8)) {
        error =
            path +
            ": the audio is not packed little-endian integer PCM of 16, 24 or "
            "32 bits";
        return nullptr;
      }
      reader->channels_ = format.mChannelsPerFrame;
      reader->sampleRate_ = static_cast<uint32_t>(format.mSampleRate);
      reader->bitDepth_ = format.mBitsPerChannel;
      reader->frames_ = packets;
      uint64_t declared = 0;
      reader->declaredFrames_ = declaredDataBytes(path, declared)
                                    ? declared / format.mBytesPerFrame
                                    : packets;
      return reader;
    }

    bool Reader::chunk(uint32_t id, std::vector<char>& body) const {
      UInt32 size = 0;
      if (AudioFileGetUserDataSize(file_->id, id, 0, &size) != noErr) {
        return false;
      }
      body.assign(size, 0);
      if (size > 0 &&
          AudioFileGetUserData(file_->id, id, 0, &size, body.data()) != noErr) {
        return false;
      }
      body.resize(size);
      return true;
    }

    // The signature is declared by the public Reader interface.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    bool Reader::read(uint64_t firstFrame, uint32_t count, int32_t* interleaved,
                      std::string& error) {
      if (count == 0) {
        return true;
      }
      uint32_t const width = bitDepth_ / 8;
      if (static_cast<uint64_t>(count) * channels_ * width >
          std::numeric_limits<UInt32>::max()) {
        error = "a read of " + std::to_string(count) +
                " frames is above the 4 GiB AudioToolbox allows in one read";
        return false;
      }
      std::vector<uint8_t> bytes(static_cast<std::size_t>(count) * channels_ *
                                 width);
      UInt32 byteCount = static_cast<UInt32>(bytes.size());
      UInt32 packets = count;
      OSStatus const status = AudioFileReadPacketData(
          file_->id, false, &byteCount, nullptr,
          static_cast<SInt64>(firstFrame), &packets, bytes.data());
      if (status != noErr) {
        error = "the audio cannot be read (" + statusText(status) + ")";
        return false;
      }
      if (packets != count) {
        error = "the file ended while reading frames";
        return false;
      }
      detail::unpack(bytes.data(), static_cast<std::size_t>(count) * channels_,
                     width, interleaved);
      return true;
    }

    // ---------------------------------------------------------------------------------------------
    // Writer
    // ---------------------------------------------------------------------------------------------

    struct Writer::File {
      // A plain handle holder: the destructor closes it, nothing else touches
      // an invariant.
      // NOLINTNEXTLINE(misc-non-private-member-variables-in-classes)
      AudioFileID id = nullptr;
      ~File() {
        if (id != nullptr) {
          AudioFileClose(id);
        }
      }
    };

    Writer::~Writer() = default;

    std::unique_ptr<Writer> Writer::create(
        std::string const& path, uint32_t channels, uint32_t sampleRate,
        uint32_t bitDepth, std::string& error, Container container) {
      if (!checkFormat(path, channels, sampleRate, bitDepth, error)) {
        return nullptr;
      }
      CFURLRef const url = urlOf(path);
      if (url == nullptr) {
        error = path + ": not a path";
        return nullptr;
      }
      std::unique_ptr<Writer> writer(new Writer());
      writer->file_.reset(new File());
      AudioStreamBasicDescription const format =
          pcmFormat(channels, sampleRate, bitDepth);
      AudioFileTypeID const type = container == Container::Wave
                                       ? kAudioFileWAVEType
                                       : kAudioFileBW64Type;
      OSStatus const status = AudioFileCreateWithURL(
          url, type, &format, kAudioFileFlags_EraseFile, &writer->file_->id);
      CFRelease(url);
      if (status != noErr) {
        error = path + ": cannot be created (" + statusText(status) + ")";
        return nullptr;
      }
      // The bext chunk of a Broadcast Wave file: AudioToolbox writes a user
      // chunk before the data, in the order it is set.
      std::vector<char> const bext = detail::defaultBext();
      OSStatus const bextStatus =
          AudioFileSetUserData(writer->file_->id, chunkId("bext"), 0,
                               static_cast<UInt32>(bext.size()), bext.data());
      if (bextStatus != noErr) {
        error = path + ": the bext chunk cannot be written (" +
                statusText(bextStatus) + ")";
        return nullptr;
      }
      writer->channels_ = channels;
      writer->bitDepth_ = bitDepth;
      return writer;
    }

    bool Writer::writeFrames(int32_t const* interleaved, std::size_t frames,
                             std::string& error) {
      if (file_ == nullptr || file_->id == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      uint32_t const width = bitDepth_ / 8;
      std::size_t const blockFrames = std::max<std::size_t>(
          1, (1u << 22) / (channels_ * width));  // blocks of about 4 MiB
      std::vector<uint8_t> bytes;
      for (std::size_t done = 0; done < frames;) {
        std::size_t const n = std::min(blockFrames, frames - done);
        bytes.resize(n * channels_ * width);
        pack(interleaved + done * channels_, n * channels_, width,
             bytes.data());
        UInt32 packets = static_cast<UInt32>(n);
        OSStatus const status = AudioFileWritePackets(
            file_->id, false, static_cast<UInt32>(bytes.size()), nullptr,
            static_cast<SInt64>(frames_), &packets, bytes.data());
        if (status != noErr || packets != n) {
          error = "the audio cannot be written (" + statusText(status) + ")";
          return false;
        }
        frames_ += n;
        done += n;
      }
      return true;
    }

    bool Writer::setChunk(uint32_t id, std::vector<char> const& body,
                          std::string& error) {
      if (file_ == nullptr || file_->id == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      if (id == chunkId("bext")) {
        error =
            "the bext chunk is written by the layer (all fields zero) and "
            "cannot "
            "be set";
        return false;
      }
      OSStatus const status = AudioFileSetUserData(
          file_->id, id, 0, static_cast<UInt32>(body.size()), body.data());
      if (status != noErr) {
        error = "a chunk cannot be written (" + statusText(status) + ")";
        return false;
      }
      return true;
    }

    bool Writer::close(std::string& error) {
      if (file_ == nullptr || file_->id == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      OSStatus const status = AudioFileClose(file_->id);
      file_->id = nullptr;
      if (status != noErr) {
        error = "the file cannot be closed (" + statusText(status) + ")";
        return false;
      }
      return true;
    }

  }  // namespace audio
}  // namespace bw64
