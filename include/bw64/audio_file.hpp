/// @file audio_file.hpp
///
/// The optional compiled audio file layer of libbw64 (CMake option
/// BW64_AUDIO_FILE, on in a root build and off as a subproject; the headers of
/// the header-only library do not include this one). It reads and writes the
/// audio of a WAV, BW64 or RF64 file as int32_t samples, and its chna, axml,
/// dbmd and other chunks as bytes, behind one interface. Integer PCM of 16, 24
/// or 32 bits. A sample is the file's value left-justified in int32_t (a 24-bit
/// sample is value << 8, a 16-bit one value << 16): nothing is converted.
///
/// ONE place decides the file backend for the whole build: the CMake cache
/// option BW64_AUDIO_BACKEND, with the values AUTO (the default: AudioToolbox
/// when the build is for an Apple platform and the framework is found,
/// libbw64's own code otherwise), AUDIOTOOLBOX and LIBBW64 (a value that cannot
/// be had is an error at configure time). Only the chosen backend is compiled
/// (audio_file_audiotoolbox.cpp or audio_file_libbw64.cpp; audio_file.cpp is
/// the shared part). The installed package records the choice in
/// bw64_AUDIO_BACKEND and exposes the library as the target bw64_audio, which
/// links AudioToolbox and CoreFoundation only for AUDIOTOOLBOX. A caller calls
/// the same interface whichever backend was built: backendName() says which.
///
/// BROADCAST WAVE: every file the Writer writes is a Broadcast Wave file (EBU
/// Tech 3285): it always holds a bext chunk of 602 bytes (Description 256,
/// Originator 32, OriginatorReference 32, OriginationDate 10, OriginationTime
/// 8, TimeReferenceLow 4, TimeReferenceHigh 4, Version 2, UMID 64, five 16-bit
/// loudness fields 10, Reserved 180) and no coding history, written before the
/// data chunk. Every field is zero except Version, which is 1 (UMID present,
/// loudness fields not defined), so the output is deterministic. The caller
/// cannot set or replace it: setChunk refuses the id 'bext' with an error.
/// Above 4 GiB the file is a BW64 file (ITU-R BS.2088) with ds64, bext
/// included; below it is a RIFF file with bext. The Reader accepts any WAV,
/// with or without bext, and chunk(chunkId("bext"), body) returns it.
///
/// What the two backends do alike: the samples of the data chunk, bit exact;
/// the declaredFrameCount() of a file cut short; a refusal of float, A-law and
/// every other format that is not integer PCM; the chunks by id.
///
/// AUDIOTOOLBOX: AudioFile does the container (PCM in a WAV, BW64 or RF64
/// file); AudioFileGetUserData and AudioFileSetUserData carry the chunks
/// AudioToolbox does not know. What AudioToolbox decides, and a file written
/// here follows: fmt is the plain 16-byte chunk, the chunks come before the
/// data, and the audio is written into its place when the file is closed.
/// Container::Bw64 is kAudioFileBW64Type, Container::Wave is
/// kAudioFileWAVEType.
///
/// LIBBW64: bw64::readFile parses the file (the format, the chunk positions,
/// ds64); the samples are read as the raw bytes of the data chunk, because
/// libbw64 reads samples as float only. libbw64 refuses a file whose data chunk
/// (or a chunk after it) is cut short, and one whose chna has a numTracks that
/// is not the number of distinct track indices: such a file is opened by a walk
/// of the chunk headers of this backend, as AudioToolbox opens it (the frames
/// that are there, and declaredFrameCount() for the rest). fmt must be PCM or
/// WAVE_FORMAT_EXTENSIBLE with the PCM subformat, a block alignment and a byte
/// rate that agree with the channels, the rate and the bits, in both ways of
/// opening; any other file is refused. A file whose chunks after the data are
/// cut keeps the chunks that are whole. A BW64 or RF64 file above 4 GiB is read
/// as libbw64 reads it (the ds64 sizes), and by the walk only for the size of
/// the data.
///
/// The LIBBW64 writer writes 16, 24 and 32 bits through libbw64's own writer,
/// bit exact (the samples go in as doubles, which hold a 32-bit integer
/// exactly). libbw64 writes a plain RIFF file and, above 4 GiB, a BW64 one, so
/// Container::Bw64 and Container::Wave differ only in the chna chunk: Bw64 has
/// the 40964 bytes libbw64 reserves for it before the data, Wave has a chna of
/// no entries. setChunk: chna in the Bw64 container (a body up to 40964 bytes,
/// written into the reserved space; the file's chna chunk stays 40964 bytes
/// long, and chunk() hands the body back without the trailing zero bytes);
/// every other chunk id except fmt, data, ds64, JUNK and the RIFF ids, written
/// after the data (the AudioToolbox backend writes them before it). Refused
/// with an error: chna in the Wave container, a chna above 1024 entries, the
/// ids named above. Neither backend checks a chna body when it is set;
/// AudioToolbox fails to open a file whose chna is not 4 bytes and numUids
/// entries of 40, or has fewer numTracks than the file has channels, so give it
/// a well-formed one.
///
/// The reader reads the file in blocks, never whole.

#ifndef BW64_AUDIO_FILE_HPP
#define BW64_AUDIO_FILE_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bw64 {
  namespace audio {

    /// The four characters of a chunk id as the reader and the writer here take
    /// them (the first character in the high byte): chunkId("chna"). Not
    /// bw64::utils::fourCC, which puts the first character in the low byte.
    uint32_t chunkId(char const (&id)[5]);

    /// "AudioToolbox" or "libbw64": the backend this library was built with.
    char const* backendName();

    /// Not thread safe: one reader, one thread.
    class Reader {
     public:
      ~Reader();

      /// Opens path (a WAV, BW64 or RF64 file with an integer PCM data chunk of
      /// 16, 24 or 32 bits). Returns null and fills error when the file cannot
      /// be read or its data is not that.
      static std::unique_ptr<Reader> open(std::string const& path,
                                          std::string& error);

      uint32_t channelCount() const { return channels_; }
      uint32_t sampleRate() const { return sampleRate_; }
      uint32_t bitDepth() const { return bitDepth_; }
      /// The frames on disk: clamped to the bytes the file holds, so a file cut
      /// inside its data is shorter here.
      uint64_t frameCount() const { return frames_; }
      /// The frames the data chunk header declares: more than frameCount() when
      /// the file is cut short. Equal to frameCount() when the headers cannot
      /// be walked.
      uint64_t declaredFrameCount() const { return declaredFrames_; }

      /// The body of the chunk id, in body. False when the file has no such
      /// chunk.
      bool chunk(uint32_t id, std::vector<char>& body) const;

      /// Sequential: up to frames frames from where the last read ended,
      /// interleaved. Returns how many; 0 is the end. Throws std::runtime_error
      /// when the file fails while reading, or when an earlier readFramesAt
      /// failed and no readFramesAt has made the position known again.
      std::size_t readFrames(int32_t* interleaved, std::size_t frames);

      /// By range: count frames from firstFrame. Returns false and fills error
      /// when the range is outside the audio or the file fails. A later
      /// sequential read continues after the range.
      bool readFramesAt(uint64_t firstFrame, uint32_t count,
                        int32_t* interleaved, std::string& error);

     private:
      Reader() = default;
      Reader(Reader const&) = delete;
      Reader& operator=(Reader const&) = delete;

      // iCount frames from firstFrame, as the file holds them in interleaved.
      // False and error on failure (the backend's).
      bool read(uint64_t firstFrame, uint32_t count, int32_t* interleaved,
                std::string& error);

      struct File;
      std::unique_ptr<File> file_;
      uint32_t channels_ = 0;
      uint32_t sampleRate_ = 0;
      uint32_t bitDepth_ = 0;
      uint64_t frames_ = 0;
      uint64_t declaredFrames_ = 0;
      uint64_t position_ = 0;  // the frame the next read starts at; above
                               // frames_ when a failed read left it unknown
    };

    /// A file of PCM samples and chunks. create, any number of writeFrames and
    /// setChunk, close. The chunks may be set at any time before close. Not
    /// copyable.
    class Writer {
     public:
      /// The kind of file: Bw64 is the ADM container (a BW64 file; the libbw64
      /// backend writes a plain RIFF file below 4 GiB, as libbw64 does); Wave
      /// is a plain RIFF/WAVE file, its id RIFF for every file below 4 GiB.
      enum class Container { Bw64, Wave };

      ~Writer();

      /// Creates path (an existing file is replaced) as a file of integer PCM,
      /// bitDepth 16, 24 or 32. Returns null and fills error when the format is
      /// refused (no channel, no sample rate, another bit depth, a block
      /// alignment above 65535 bytes, a byte rate above 4294967295) or the file
      /// cannot be created.
      static std::unique_ptr<Writer> create(
          std::string const& path, uint32_t channels, uint32_t sampleRate,
          uint32_t bitDepth, std::string& error,
          Container container = Container::Bw64);

      /// frames frames of interleaved samples, left-justified in int32_t; the
      /// bits below the bit depth are dropped.
      bool writeFrames(int32_t const* interleaved, std::size_t frames,
                       std::string& error);
      /// The chunk id with body as its body; a second call for the same id
      /// replaces the first. False and error when the backend cannot store that
      /// chunk in that container (see the top of this file).
      bool setChunk(uint32_t id, std::vector<char> const& body,
                    std::string& error);
      /// Writes the audio and the chunks into the file and closes it. False and
      /// error on failure; the file is closed anyway.
      bool close(std::string& error);

      uint64_t framesWritten() const { return frames_; }

     private:
      Writer() = default;
      Writer(Writer const&) = delete;
      Writer& operator=(Writer const&) = delete;

      // The format checks every backend makes before it creates a file
      // (audio_file.cpp).
      static bool checkFormat(std::string const& path, uint32_t channels,
                              uint32_t sampleRate, uint32_t bitDepth,
                              std::string& error);

      struct File;
      std::unique_ptr<File> file_;
      uint32_t channels_ = 0;
      uint32_t bitDepth_ = 0;
      uint64_t frames_ = 0;
    };

  }  // namespace audio
}  // namespace bw64

#endif  // #ifndef BW64_AUDIO_FILE_HPP
