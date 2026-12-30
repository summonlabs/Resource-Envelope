#include <iostream>
#include <string>

#include "support/testing.hpp"

int main(int argc, char** argv) {
  for (int index = 1; index + 1 < argc; ++index) {
    if (std::string(argv[index]) == "--case") ::testing::only_case() = argv[index + 1];
  }
  int status = ::testing::run_all();
  std::cout.flush();
  return status;
}
