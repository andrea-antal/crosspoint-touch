#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

class HalMemory {
 public:
  using PsramBuffer = std::unique_ptr<uint8_t[]>;
  static inline bool available = true;
  static PsramBuffer allocatePsram(const size_t bytes) { return PsramBuffer(available ? new uint8_t[bytes] : nullptr); }
};
