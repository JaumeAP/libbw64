// The libbw64 backend of bw64/audio_file.hpp (BW64_AUDIO_BACKEND=LIBBW64, the
// AUTO choice off Apple): bw64::readFile and the writer of libbw64. What it
// supports and refuses is written at the top of bw64/audio_file.hpp.

#include "audio_file_internal.hpp"

#include "bw64/audio_file.hpp"
#include "bw64/bw64.hpp"
#include "bw64/chunks.hpp"
#include "bw64/reader.hpp"
#include "bw64/utils.hpp"
#include "bw64/writer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bw64 {
  namespace audio {

    namespace {

      // libbw64 reads its ids from the file as little-endian integers; chunkId
      // puts the first character in the high byte.
      uint32_t swapId(uint32_t id) {
        return (id >> 24) | ((id >> 8) & 0x0000FF00u) |
               ((id << 8) & 0x00FF0000u) | (id << 24);
      }

      uint32_t leU16(unsigned char const* bytes) {
        return static_cast<uint32_t>(bytes[0]) |
               (static_cast<uint32_t>(bytes[1]) << 8);
      }

      uint32_t leU32(unsigned char const* bytes) {
        return leU16(bytes) | (leU16(bytes + 2) << 16);
      }

      uint64_t leU64(unsigned char const* bytes) {
        return static_cast<uint64_t>(leU32(bytes)) |
               (static_cast<uint64_t>(leU32(bytes + 4)) << 32);
      }

      struct ChunkPosition {
        uint32_t id;  // as chunkId
        uint64_t size;
        uint64_t position;  // of the chunk's header
      };

      // What the reader keeps of a file: its format, where the audio is and the
      // chunks it holds.
      struct Layout {
        uint32_t channels = 0;
        uint32_t sampleRate = 0;
        uint32_t bitDepth = 0;
        uint64_t dataStart = 0;
        uint64_t declaredBytes = 0;  // the size the data chunk declares
        uint64_t availableBytes = 0;  // the bytes of it the file holds
        std::vector<ChunkPosition> chunks;
      };

      bool pcmFormatOk(uint32_t channels, uint32_t rate, uint32_t bits,
                       uint32_t byteRate, uint32_t align) {
        uint64_t const expected = static_cast<uint64_t>(channels) * (bits / 8);
        return channels != 0 && rate != 0 &&
               (bits == 16 || bits == 24 || bits == 32) && align == expected &&
               byteRate == static_cast<uint64_t>(rate) * expected;
      }

      // The walk of the chunk headers this backend falls back on when libbw64
      // refuses a file: a data chunk cut short ("chunk ends after end of
      // file"), a chna whose numTracks is not the number of distinct track
      // indices (libbw64 insists on it), a chunk after the data that is cut.
      // fmt must be integer PCM as libbw64 takes it, and come with a data
      // chunk; the chunks before the data must be whole, a chunk after it that
      // is cut ends the walk. False when the file is not that.
      bool walkFile(std::string const& path, Layout& layout) {
        std::ifstream file(path, std::ios::binary);
        file.seekg(0, std::ios::end);
        uint64_t const fileSize = static_cast<uint64_t>(file.tellg());
        file.seekg(0, std::ios::beg);
        unsigned char riff[12];
        if (!file.read(reinterpret_cast<char*>(riff), sizeof(riff)) ||
            std::memcmp(riff + 8, "WAVE", 4) != 0 ||
            (std::memcmp(riff, "RIFF", 4) != 0 &&
             std::memcmp(riff, "RF64", 4) != 0 &&
             std::memcmp(riff, "BW64", 4) != 0)) {
          return false;
        }
        uint64_t ds64Data = 0;
        bool haveDs64 = false;
        bool haveFmt = false;
        bool haveData = false;
        uint64_t position = 12;
        while (position + 8 <= fileSize) {
          unsigned char header[8];
          file.clear();
          file.seekg(static_cast<std::streamoff>(position));
          if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) {
            return false;
          }
          uint32_t const size32 = leU32(header + 4);
          uint64_t const body = position + 8;
          uint32_t const id = (static_cast<uint32_t>(header[0]) << 24) |
                              (static_cast<uint32_t>(header[1]) << 16) |
                              (static_cast<uint32_t>(header[2]) << 8) |
                              static_cast<uint32_t>(header[3]);
          if (std::memcmp(header, "data", 4) == 0) {
            if (!haveFmt) {
              return false;
            }
            uint64_t const declared =
                size32 != 0xFFFFFFFFu ? size32
                                      : (haveDs64 ? ds64Data : fileSize - body);
            uint64_t const available = fileSize - body;
            if (!haveData) {
              layout.dataStart = body;
              layout.declaredBytes = declared;
              layout.availableBytes = std::min(declared, available);
              haveData = true;
            }
            layout.chunks.push_back({id, declared, position});
            if (declared > available) {
              break;  // cut inside the data: nothing follows
            }
            position = body + declared + (declared & 1u);
            continue;
          }
          if (size32 == 0xFFFFFFFFu ||
              body + size32 + (size32 & 1u) > fileSize) {
            if (haveData) {
              break;  // a chunk after the data that is cut
            }
            return false;
          }
          std::vector<unsigned char> bytes(size32);
          if (size32 > 0 && !file.read(reinterpret_cast<char*>(bytes.data()),
                                       static_cast<std::streamsize>(size32))) {
            return false;
          }
          if (std::memcmp(header, "ds64", 4) == 0 && size32 >= 16) {
            ds64Data = leU64(bytes.data() + 8);
            haveDs64 = true;
          } else if (std::memcmp(header, "fmt ", 4) == 0) {
            uint32_t const tag = size32 >= 2 ? leU16(bytes.data()) : 0;
            bool const plain =
                tag == 1 && size32 >= 16 &&
                (size32 == 16 ||
                 (size32 == 18 && leU16(bytes.data() + 16) == 0));
            bool const extensible = tag == 0xFFFE && size32 == 40 &&
                                    leU16(bytes.data() + 16) == 22 &&
                                    leU16(bytes.data() + 24) == 1;
            if ((!plain && !extensible) ||
                !pcmFormatOk(leU16(bytes.data() + 2), leU32(bytes.data() + 4),
                             leU16(bytes.data() + 14), leU32(bytes.data() + 8),
                             leU16(bytes.data() + 12))) {
              return false;
            }
            layout.channels = leU16(bytes.data() + 2);
            layout.sampleRate = leU32(bytes.data() + 4);
            layout.bitDepth = leU16(bytes.data() + 14);
            haveFmt = true;
          }
          layout.chunks.push_back({id, size32, position});
          position = body + size32 + (size32 & 1u);
        }
        return haveFmt && haveData;
      }

      // The chna space libbw64 reserves before the data: 1024 entries of 40
      // bytes and the 4-byte head.
      std::size_t const kChnaSpace = bw64::MAX_NUMBER_OF_UIDS * 40 + 4;

    }  // namespace

    char const* backendName() { return "libbw64"; }

    // ---------------------------------------------------------------------------------------------
    // Reader
    // ---------------------------------------------------------------------------------------------

    struct Reader::File {
      std::ifstream stream;
      uint64_t dataStart = 0;
      std::vector<ChunkPosition> chunks;
    };

    Reader::~Reader() = default;

    std::unique_ptr<Reader> Reader::open(std::string const& path,
                                         std::string& error) {
      Layout layout;
      try {
        std::unique_ptr<bw64::Bw64Reader> const parsed = bw64::readFile(path);
        layout.channels = parsed->channels();
        layout.sampleRate = parsed->sampleRate();
        layout.bitDepth = parsed->bitDepth();
        std::shared_ptr<bw64::DataChunk> const data = parsed->dataChunk();
        layout.declaredBytes = data->size();
        layout.availableBytes = data->size();
        for (bw64::ChunkHeader const& header : parsed->chunks()) {
          if (header.id == bw64::utils::fourCC("data")) {
            layout.dataStart = header.position + 8;
          }
          layout.chunks.push_back(
              {swapId(header.id), header.size, header.position});
        }
      } catch (std::exception const& e) {
        layout = Layout();
        if (!walkFile(path, layout)) {
          error =
              path + ": cannot be opened as an audio file (" + e.what() + ")";
          return nullptr;
        }
      }
      uint32_t const align = layout.channels * (layout.bitDepth / 8);
      std::unique_ptr<Reader> reader(new Reader());
      reader->file_.reset(new File());
      reader->file_->stream.open(path, std::ios::binary);
      if (!reader->file_->stream) {
        error = path + ": cannot be opened as an audio file";
        return nullptr;
      }
      reader->file_->dataStart = layout.dataStart;
      reader->file_->chunks = layout.chunks;
      reader->channels_ = layout.channels;
      reader->sampleRate_ = layout.sampleRate;
      reader->bitDepth_ = layout.bitDepth;
      reader->frames_ = layout.availableBytes / align;
      reader->declaredFrames_ = layout.declaredBytes / align;
      return reader;
    }

    bool Reader::chunk(uint32_t id, std::vector<char>& out) const {
      if (id == chunkId("data")) {
        return false;  // the audio is read with readFrames, never as a chunk
      }
      for (ChunkPosition const& entry : file_->chunks) {
        if (entry.id != id) {
          continue;
        }
        std::vector<char> body(static_cast<std::size_t>(entry.size));
        file_->stream.clear();
        file_->stream.seekg(static_cast<std::streamoff>(entry.position + 8));
        if (!body.empty() &&
            !file_->stream.read(body.data(),
                                static_cast<std::streamsize>(body.size()))) {
          return false;
        }
        // libbw64 writes chna into 1024 reserved entries: the body is the 4
        // bytes and the numUids entries of 40 bytes, and the rest of the chunk
        // is zero bytes that are not part of it.
        if (id == chunkId("chna") && body.size() > 4) {
          uint64_t const used =
              4 +
              static_cast<uint64_t>(leU16(
                  reinterpret_cast<unsigned char const*>(body.data()) + 2)) *
                  40;
          if (used < body.size() &&
              std::all_of(
                  body.begin() + static_cast<std::ptrdiff_t>(used), body.end(),
                  [](char c) { return c == 0; })) {
            body.resize(static_cast<std::size_t>(used));
          }
        }
        out = std::move(body);
        return true;
      }
      return false;
    }

    // The parameter order is fixed by the public Reader interface.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    bool Reader::read(uint64_t firstFrame, uint32_t count, int32_t* interleaved,
                      std::string& error) {
      if (count == 0) {
        return true;
      }
      uint32_t const width = bitDepth_ / 8;
      std::vector<uint8_t> bytes(static_cast<std::size_t>(count) * channels_ *
                                 width);
      file_->stream.clear();
      file_->stream.seekg(static_cast<std::streamoff>(
          file_->dataStart + firstFrame * channels_ * width));
      if (!file_->stream.read(reinterpret_cast<char*>(bytes.data()),
                              static_cast<std::streamsize>(bytes.size()))) {
        error = "the audio cannot be read: the file ended while reading frames";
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
      // NOLINTBEGIN(misc-non-private-member-variables-in-classes): private
      // implementation holder, only Writer reaches it
      std::unique_ptr<bw64::Bw64Writer> writer;
      Container container = Container::Bw64;
      std::map<uint32_t, std::vector<char>>
          chunks;  // by chunkId; written when the file is closed
      std::vector<double> block;
      // NOLINTEND(misc-non-private-member-variables-in-classes)
      ~File() {
        try {
          if (writer != nullptr) {
            writer->close();  // libbw64's destructor would throw out of a
                              // destructor
          }
          // A destructor must not throw: closing is best effort.
          // NOLINTNEXTLINE(bugprone-empty-catch)
        } catch (std::exception const&) {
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
      std::unique_ptr<Writer> writer(new Writer());
      writer->file_.reset(new File());
      writer->file_->container = container;
      try {
        // The bext chunk of a Broadcast Wave file goes first (libbw64 writes it
        // after fmt, before the data); a plain WAVE file then gets the 4-byte
        // chna of no entries in place of the reserved chna space.
        std::vector<std::shared_ptr<bw64::Chunk>> before;
        before.push_back(std::make_shared<bw64::UnknownChunk>(
            swapId(chunkId("bext")), detail::defaultBext()));
        if (container == Container::Wave) {
          before.push_back(std::make_shared<bw64::ChnaChunk>());
        }
        writer->file_->writer.reset(new bw64::Bw64Writer(
            path.c_str(), static_cast<uint16_t>(channels), sampleRate,
            static_cast<uint16_t>(bitDepth), before));
      } catch (std::exception const& e) {
        error = path + ": cannot be created (" + e.what() + ")";
        return nullptr;
      }
      writer->channels_ = channels;
      writer->bitDepth_ = bitDepth;
      return writer;
    }

    bool Writer::writeFrames(int32_t const* interleaved, std::size_t frames,
                             std::string& error) {
      if (file_ == nullptr || file_->writer == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      // libbw64 takes floating point samples in [-1, 1) and scales them by
      // 2^(bits - 1): a left-justified 32-bit integer divided by 2^31 is exact
      // in a double, and so is the product, so the integer comes out as it went
      // in. The bits below the bit depth are cleared first, as the AudioToolbox
      // backend drops them.
      uint32_t const keep = ~static_cast<uint32_t>(0) << (32 - bitDepth_);
      std::size_t const blockFrames =
          std::max<std::size_t>(1, (1u << 18) / channels_);
      for (std::size_t done = 0; done < frames;) {
        std::size_t const n = std::min(blockFrames, frames - done);
        file_->block.resize(n * channels_);
        for (std::size_t i = 0; i < file_->block.size(); ++i) {
          file_->block[i] =
              static_cast<double>(static_cast<int32_t>(
                  static_cast<uint32_t>(interleaved[done * channels_ + i]) &
                  keep)) /
              2147483648.0;
        }
        try {
          file_->writer->write(file_->block.data(), n);
        } catch (std::exception const& e) {
          error = std::string("the audio cannot be written (") + e.what() + ")";
          return false;
        }
        frames_ += n;
        done += n;
      }
      return true;
    }

    bool Writer::setChunk(uint32_t id, std::vector<char> const& body,
                          std::string& error) {
      if (file_ == nullptr || file_->writer == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      if (id == chunkId("fmt ") || id == chunkId("data") ||
          id == chunkId("ds64") || id == chunkId("JUNK") ||
          id == chunkId("RIFF") || id == chunkId("RF64") ||
          id == chunkId("BW64") || id == chunkId("WAVE")) {
        error =
            "the chunk '" +
            std::string({static_cast<char>(id >> 24),
                         static_cast<char>(id >> 16),
                         static_cast<char>(id >> 8), static_cast<char>(id)}) +
            "' belongs to the container: the libbw64 backend does not set it";
        return false;
      }
      if (id == chunkId("bext")) {
        error =
            "the bext chunk is written by the layer (all fields zero) and "
            "cannot "
            "be set";
        return false;
      }
      if (id == chunkId("chna") && file_->container == Container::Wave) {
        error =
            "the libbw64 backend sets no chna chunk in a Wave container "
            "(libbw64 "
            "reserves its space in the BW64 container only)";
        return false;
      }
      if (id == chunkId("chna") && body.size() > kChnaSpace) {
        error = "the chna chunk of " + std::to_string(body.size()) +
                " bytes is above the " + std::to_string(kChnaSpace) +
                " bytes (1024 entries) libbw64 reserves for it";
        return false;
      }
      if (body.size() >= std::numeric_limits<uint32_t>::max()) {
        error = "a chunk of " + std::to_string(body.size()) +
                " bytes is not a chunk this backend writes";
        return false;
      }
      file_->chunks[id] = body;
      return true;
    }

    bool Writer::close(std::string& error) {
      if (file_ == nullptr || file_->writer == nullptr) {
        error = "the audio file is closed";
        return false;
      }
      std::unique_ptr<bw64::Bw64Writer> writer = std::move(file_->writer);
      try {
        for (auto const& entry : file_->chunks) {
          std::shared_ptr<bw64::UnknownChunk> const body =
              std::make_shared<bw64::UnknownChunk>(swapId(entry.first),
                                                   entry.second);
          if (entry.first == chunkId("chna")) {
            writer->overwriteChunk(
                bw64::utils::fourCC("chna"),
                body);  // into the reserved space, before the data
          } else {
            writer->setAxmlChunk(
                body);  // libbw64 writes it after the data, whatever its id
          }
        }
        writer->close();
      } catch (std::exception const& e) {
        error = std::string("the file cannot be closed (") + e.what() + ")";
        try {
          writer->close();
          // Best-effort close after a failure: the original error is reported.
          // NOLINTNEXTLINE(bugprone-empty-catch)
        } catch (std::exception const&) {
        }
        return false;
      }
      return true;
    }

  }  // namespace audio
}  // namespace bw64
