#pragma once

#include <cstdlib>

#include "RigPack.h"
#include "lzma/LzmaDec.h"

namespace keshin2d {

class FeatureDecoder {
public:
  ~FeatureDecoder() { LzmaDec_FreeProbs(&decoder_, &allocator_); }

  bool begin(const RigPack& pack, uint8_t* output, size_t capacity) {
    length_ = pack.atlasDecodedSize();
    source_ = pack.atlasCompressed();
    sourceSize_ = pack.atlasCompressedSize();
    consumed_ = 0;
    if (!length_ || length_ > capacity ||
        LzmaDec_AllocateProbs(&decoder_, pack.atlasProperties(), LZMA_PROPS_SIZE, &allocator_) != SZ_OK)
      return false;
    decoder_.dic = output;
    decoder_.dicBufSize = length_;
    LzmaDec_Init(&decoder_);
    return true;
  }

  size_t readyBytes() const { return decoder_.dicPos; }
  size_t length() const { return length_; }

  bool decodeTo(size_t offset) {
    if (offset < readyBytes() || offset > length_) return false;
    SizeT consumed = sourceSize_ - consumed_;
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    const bool end = offset == length_;
    const auto code = LzmaDec_DecodeToDic(&decoder_, offset, source_ + consumed_, &consumed,
                                        end ? LZMA_FINISH_END : LZMA_FINISH_ANY, &status);
    consumed_ += consumed;
    return code == SZ_OK && readyBytes() == offset &&
        (end ? status == LZMA_STATUS_FINISHED_WITH_MARK && consumed_ == sourceSize_ :
               status == LZMA_STATUS_NOT_FINISHED);
  }

private:
  inline static const ISzAlloc allocator_{
      [](ISzAllocPtr, size_t size) { return std::malloc(size); },
      [](ISzAllocPtr, void* pointer) { std::free(pointer); },
  };
  CLzmaDec decoder_{};
  const uint8_t* source_ = nullptr;
  size_t sourceSize_ = 0, consumed_ = 0, length_ = 0;
};

}  // namespace keshin2d
