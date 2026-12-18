#include <cstdlib>
#include <iostream>
#include <bw64/bw64.hpp>
#include <bw64/utils.hpp>

using namespace bw64;

// Example program: an uncaught library exception ends it.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char const* argv[]) {
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " [BW64_FILE]" << '\n';
    exit(1);
  }
  auto bw64File = readFile(argv[1]);

  std::cout << "Format:" << '\n';
  std::cout << " - formatTag: " << bw64File->formatTag() << '\n';
  std::cout << " - channels: " << bw64File->channels() << '\n';
  std::cout << " - sampleRate: " << bw64File->sampleRate() << '\n';
  std::cout << " - bitDepth: " << bw64File->bitDepth() << '\n';
  std::cout << " - numerOfFrames: " << bw64File->numberOfFrames() << '\n';

  std::cout << "chunkIds:" << '\n';
  for (auto& chunk : bw64File->chunks()) {
    std::cout << " - " << '\'' << utils::fourCCToStr(chunk.id) << '\'' << '\n';
  }

  if (bw64File->hasChunk(utils::fourCC("chna"))) {
    if (auto chnaChunk = bw64File->chnaChunk()) {
      std::cout << "ChnaChunk:" << '\n';
      std::cout << " - numTracks: " << chnaChunk->numTracks() << '\n';
      std::cout << " - numUids: " << chnaChunk->numUids() << '\n';
      std::cout << " - audioIds:" << '\n';
      for (auto audioId : chnaChunk->audioIds()) {
        std::cout << "   - ";
        std::cout << audioId.trackIndex() << ", " << audioId.uid() << ", "
                  << audioId.trackRef() << ", " << audioId.packRef() << '\n';
      }
    }
  }
  return 0;
}
