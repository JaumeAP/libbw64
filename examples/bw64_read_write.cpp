#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <bw64/bw64.hpp>

using namespace bw64;

const unsigned int BLOCK_SIZE = 4096;

// Example program: an uncaught library exception ends it.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char const* argv[]) {
  if (argc != 3) {
    std::cout << "usage: " << argv[0] << " [INFILE] [OUTFILE]" << '\n';
    exit(1);
  }
  auto inFile = readFile(argv[1]);

  std::cout << "Format:" << '\n';
  std::cout << " - formatTag: " << inFile->formatTag() << '\n';
  std::cout << " - channels: " << inFile->channels() << '\n';
  std::cout << " - sampleRate: " << inFile->sampleRate() << '\n';
  std::cout << " - bitDepth: " << inFile->bitDepth() << '\n';
  std::cout << " - numerOfFrames: " << inFile->numberOfFrames() << '\n';

  auto outFile = writeFile(argv[2], inFile->channels(), inFile->sampleRate(),
                           inFile->bitDepth());

  std::vector<float> buffer(static_cast<std::size_t>(BLOCK_SIZE) *
                            inFile->channels());
  while (!inFile->eof()) {
    auto readFrames = inFile->read(&buffer[0], BLOCK_SIZE);
    outFile->write(&buffer[0], readFrames);
  }

  return 0;
}
