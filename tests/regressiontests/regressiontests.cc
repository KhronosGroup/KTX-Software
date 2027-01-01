// Copyright 2026 The Khronos Group Inc.
// SPDX-License-Identifier: Apache-2.0

#include <algorithm>
#include <limits.h>
#include <memory>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "ktx.h"
#include "ktxint.h"
#include "texture.h"
#include "texture1.h"
#include "texture2.h"
#include "gl_format.h"
#include "gtest/gtest.h"

// Wraps ktxTexture_Destroy macro into a function so that it can be passed as
// deleter to C++ smart pointers
static void ktxTexture_Deleter(ktxTexture* texture) { ktxTexture_Destroy(texture); }

// Alias long unique_ptr types
typedef std::unique_ptr<ktxTexture, decltype(ktxTexture_Deleter)*> ktxTexture_unique_ptr;
typedef std::unique_ptr<ktxHashList, decltype(ktxHashList_Destroy)*> ktxHashList_unique_ptr;

/////////////////////////////////////////
// Image data sizes of large textures
////////////////////////////////////////

namespace {

struct LargeTextureCase {
    const char* name;
    ktx_uint32_t glInternalformat;
    VkFormat vkFormat;
    ktx_uint32_t width, height, depth;
    ktx_uint32_t numLevels, numLayers, numFaces;
    ktx_uint64_t level0UnpaddedRowsSize; // Expected size of level 0, if it fits.
};

ktxTextureCreateInfo
createInfoFor(const LargeTextureCase& c)
{
    ktxTextureCreateInfo createInfo = {};
    createInfo.glInternalformat = c.glInternalformat;
    createInfo.vkFormat = c.vkFormat;
    createInfo.baseWidth = c.width;
    createInfo.baseHeight = c.height;
    createInfo.baseDepth = c.depth;
    createInfo.numDimensions = c.depth > 1 ? 3 : 2;
    createInfo.numLevels = c.numLevels;
    createInfo.numLayers = c.numLayers;
    createInfo.numFaces = c.numFaces;
    createInfo.isArray = c.numLayers > 1;
    return createInfo;
}

bool
fitsInSizeT(ktx_uint64_t size)
{
    return (ktx_size_t)size == size;
}

// Format of a texture whose expected layout is calculated below.
struct LayoutFormat {
    ktx_uint32_t blockBytes;
    ktx_uint32_t blockWidth, blockHeight;
    bool compressed;
};

ktx_uint64_t
roundUp(ktx_uint64_t value, ktx_uint64_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

// The size of each level and its offset in the image data as the KTX
// specifications define them: KTX 1 rows of uncompressed formats are padded
// to 4 bytes and levels are stored from level 0; KTX 2 rows are not padded,
// levels are stored from the smallest and each level is aligned to
// lcm(block size, 4). Calculated in 64 bits for cases known to fit.
struct ExpectedLayout {
    ktx_uint64_t levelSize[32];
    ktx_uint64_t levelOffset[32];
    ktx_uint64_t dataSize;
};

ExpectedLayout
expectedLayout(const LargeTextureCase& c, const LayoutFormat& f,
               ktxFormatVersionEnum fv)
{
    ExpectedLayout e = {};
    for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
        ktx_uint64_t width = std::max(1u, c.width >> level);
        ktx_uint64_t height = std::max(1u, c.height >> level);
        ktx_uint64_t depth = std::max(1u, c.depth >> level);
        ktx_uint64_t rowBytes = (width + f.blockWidth - 1) / f.blockWidth
                              * f.blockBytes;
        if (fv == KTX_FORMAT_VERSION_ONE && !f.compressed)
            rowBytes = roundUp(rowBytes, 4);
        e.levelSize[level] = rowBytes
                           * ((height + f.blockHeight - 1) / f.blockHeight)
                           * depth * c.numFaces * c.numLayers;
    }
    if (fv == KTX_FORMAT_VERSION_ONE) {
        for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
            e.levelOffset[level] = e.dataSize;
            e.dataSize += e.levelSize[level];
        }
    } else {
        ktx_uint64_t alignment = f.blockBytes;
        while (alignment % 4 != 0)
            alignment += f.blockBytes;
        for (ktx_uint32_t level = c.numLevels; level-- > 0;) {
            e.levelOffset[level] = e.dataSize;
            e.dataSize += level > 0 ? roundUp(e.levelSize[level], alignment)
                                    : e.levelSize[level];
        }
    }
    return e;
}

// Check the level sizes and offsets of a texture and the offset of the image
// of its last layer and last face or depth slice in each level.
void
checkLayout(ktxTexture* texture, const LargeTextureCase& c,
            const ExpectedLayout& e, ktxFormatVersionEnum fv)
{
    for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
        SCOPED_TRACE(level);
        ktx_uint64_t depth = std::max(1u, c.depth >> level);
        ktx_uint64_t layerSize = e.levelSize[level] / c.numLayers;
        ktx_uint64_t imageSize = layerSize / c.numFaces / depth;
        ktx_uint32_t lastFaceSlice = c.numFaces > 1 ? c.numFaces - 1
                                                    : (ktx_uint32_t)depth - 1;
        ktx_size_t offset = 0;

        EXPECT_EQ(ktxTexture_calcLevelSize(texture, level, fv),
                  e.levelSize[level]);
        if (fv == KTX_FORMAT_VERSION_ONE) {
            EXPECT_EQ(ktxTexture1_calcLevelOffset((ktxTexture1*)texture, level),
                      e.levelOffset[level]);
        } else {
            ktxTexture2* texture2 = (ktxTexture2*)texture;
            EXPECT_EQ(ktxTexture2_calcLevelOffset(texture2, level),
                      e.levelOffset[level]);
            // The level index ktxTexture2_Create builds from these.
            EXPECT_EQ(texture2->_private->_levelIndex[level].byteOffset,
                      e.levelOffset[level]);
            EXPECT_EQ(texture2->_private->_levelIndex[level].uncompressedByteLength,
                      e.levelSize[level]);
        }
        ASSERT_EQ(ktxTexture_GetImageOffset(texture, level, c.numLayers - 1,
                                            lastFaceSlice, &offset),
                  KTX_SUCCESS);
        EXPECT_EQ(offset, e.levelOffset[level]
                          + (c.numLayers - 1) * layerSize
                          + lastFaceSlice * imageSize);
    }
}

} // namespace

// ktxTexture_calcImageSize used float and 32-bit arithmetic. Widths above
// 2^24 were rounded, UINT32_MAX was rounded to 2^32 before conversion to
// ktx_uint32_t (undefined) and block count products above 4GiB wrapped, so
// image data could be allocated smaller than the images. The depth block
// count was (depth + blockDepth - 1) / blockDepth, which wraps for depths near
// UINT32_MAX.
TEST(ktxTexture_calcLevelSize, IsExactForLargeImages) {
    const LargeTextureCase cases[] = {
        {"width above float precision", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         (1u << 24) + 1, 1, 1, 1, 1, 1, 4 * ((1ull << 24) + 1)},
        {"width rounding past UINT32_MAX", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         UINT32_MAX, 1, 1, 1, 1, 1, 4ull * UINT32_MAX},
        {"block count product above 32 bits",
         GL_COMPRESSED_RGBA_ASTC_4x4_KHR, VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
         0xfffffffe, 0x7fff, 1, 1, 1, 1, 16ull * 0x40000000 * 0x2000},
        {"large level", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         1u << 31, 0x70000000, 1, 1, 1, 1, 4ull * (1ull << 31) * 0x70000000},
        {"3D ASTC with UINT32_MAX depth", 0, VK_FORMAT_ASTC_3x3x3_UNORM_BLOCK_EXT,
         3, 3, UINT32_MAX, 1, 1, 1, 16ull * (UINT32_MAX / 3)},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.name);
        ktxTextureCreateInfo createInfo = createInfoFor(c);

        ktxTexture2* texture2 = nullptr;
        auto result = ktxTexture2_Create(&createInfo,
                                         KTX_TEXTURE_CREATE_NO_STORAGE, &texture2);
        ktxTexture_unique_ptr texture2_raii{ktxTexture(texture2), ktxTexture_Deleter};
        if (!fitsInSizeT(c.level0UnpaddedRowsSize)) {
            EXPECT_EQ(result, KTX_OUT_OF_MEMORY);
            continue;
        }
        ASSERT_EQ(result, KTX_SUCCESS);
        EXPECT_EQ(ktxTexture_calcLevelSize(ktxTexture(texture2), 0,
                                           KTX_FORMAT_VERSION_TWO),
                  c.level0UnpaddedRowsSize);
        // The size of the storage ktxTexture2_Create would allocate.
        EXPECT_EQ(texture2->_private->_levelIndex[0].uncompressedByteLength,
                  c.level0UnpaddedRowsSize);
    }
}

// Accepted multi-level textures: the level sizes and offsets, including KTX 1
// row padding and KTX 2 level alignment, are exact. In each at least one KTX 2
// level after the first is larger than 4GiB, which _KTX_PADN truncated when it
// cast its result to ktx_uint32_t.
TEST(ktxTexture_calcLevelOffset, IsExactForLargeMultiLevelTextures) {
    const LayoutFormat rgb8 = {3, 1, 1, false};
    const LayoutFormat astc6x6 = {16, 6, 6, true};
    const struct {
        LargeTextureCase c;
        LayoutFormat format;
    } cases[] = {
        {{"2D RGB8, odd sizes at every level", GL_RGB8, VK_FORMAT_R8G8B8_UNORM,
          0x1ffff, 0xffff, 1, 17, 1, 1, 0}, rgb8},
        {{"cube map array RGB8", GL_RGB8, VK_FORMAT_R8G8B8_UNORM,
          0x7fff, 0x7fff, 1, 15, 2, 6, 0}, rgb8},
        {{"3D RGB8", GL_RGB8, VK_FORMAT_R8G8B8_UNORM,
          0xfff, 0xfff, 0xfff, 12, 1, 1, 0}, rgb8},
        {{"2D ASTC 6x6", GL_COMPRESSED_RGBA_ASTC_6x6_KHR,
          VK_FORMAT_ASTC_6x6_UNORM_BLOCK,
          0x100001, 0x100001, 1, 21, 1, 1, 0}, astc6x6},
    };

    // Independently calculated values for the first case.
    const ExpectedLayout first1 = expectedLayout(cases[0].c, rgb8,
                                                 KTX_FORMAT_VERSION_ONE);
    const ExpectedLayout first2 = expectedLayout(cases[0].c, rgb8,
                                                 KTX_FORMAT_VERSION_TWO);
    EXPECT_EQ(first1.levelSize[0], 25769410560ull);
    EXPECT_EQ(first1.dataSize, 34358951944ull);
    EXPECT_EQ(first2.levelSize[1], 6442156035ull);
    EXPECT_EQ(first2.levelOffset[0], 8589344964ull);
    EXPECT_EQ(first2.dataSize, 34358558919ull);

    for (const auto& tc : cases) {
        const LargeTextureCase& c = tc.c;
        SCOPED_TRACE(c.name);
        ktxTextureCreateInfo createInfo = createInfoFor(c);

        const ExpectedLayout e1 = expectedLayout(c, tc.format,
                                                 KTX_FORMAT_VERSION_ONE);
        ktxTexture1* texture1 = nullptr;
        auto result = ktxTexture1_Create(&createInfo,
                                         KTX_TEXTURE_CREATE_NO_STORAGE, &texture1);
        ktxTexture_unique_ptr texture1_raii{ktxTexture(texture1), ktxTexture_Deleter};
        if (fitsInSizeT(e1.dataSize)) {
            ASSERT_EQ(result, KTX_SUCCESS);
            checkLayout(ktxTexture(texture1), c, e1, KTX_FORMAT_VERSION_ONE);
        } else {
            EXPECT_EQ(result, KTX_OUT_OF_MEMORY);
        }

        const ExpectedLayout e2 = expectedLayout(c, tc.format,
                                                 KTX_FORMAT_VERSION_TWO);
        ktxTexture2* texture2 = nullptr;
        result = ktxTexture2_Create(&createInfo,
                                    KTX_TEXTURE_CREATE_NO_STORAGE, &texture2);
        ktxTexture_unique_ptr texture2_raii{ktxTexture(texture2), ktxTexture_Deleter};
        if (fitsInSizeT(e2.dataSize)) {
            ASSERT_EQ(result, KTX_SUCCESS);
            checkLayout(ktxTexture(texture2), c, e2, KTX_FORMAT_VERSION_TWO);
        } else {
            EXPECT_EQ(result, KTX_OUT_OF_MEMORY);
        }
    }
}

// Each case exceeds 2^64 bytes through a different factor of the data size,
// so it can never fit in a ktx_size_t.
TEST(ktxTexture_Create, FailsWhenImageDataSizeDoesNotFit) {
    const LargeTextureCase cases[] = {
        {"width and height", GL_RGBA32F, VK_FORMAT_R32G32B32A32_SFLOAT,
         UINT32_MAX, UINT32_MAX, 1, 1, 1, 1, 0},
        {"depth", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         1u << 16, 1u << 16, 1u << 31, 1, 1, 1, 0},
        {"layers", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         1u << 16, 1u << 16, 1, 1, 1u << 31, 1, 0},
        {"faces", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         1u << 30, 1u << 30, 1, 1, 1, 6, 0},
        {"levels", GL_RGBA8, VK_FORMAT_R8G8B8A8_UNORM,
         1u << 31, 0x70000000, 1, 2, 1, 1, 0},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.name);
        ktxTextureCreateInfo createInfo = createInfoFor(c);

        ktxTexture1* texture1 = nullptr;
        auto result = ktxTexture1_Create(&createInfo,
                                         KTX_TEXTURE_CREATE_NO_STORAGE, &texture1);
        ktxTexture_unique_ptr texture1_raii{ktxTexture(texture1), ktxTexture_Deleter};
        EXPECT_EQ(result, KTX_OUT_OF_MEMORY);

        ktxTexture2* texture2 = nullptr;
        result = ktxTexture2_Create(&createInfo,
                                    KTX_TEXTURE_CREATE_NO_STORAGE, &texture2);
        ktxTexture_unique_ptr texture2_raii{ktxTexture(texture2), ktxTexture_Deleter};
        EXPECT_EQ(result, KTX_OUT_OF_MEMORY);
    }
}

/////////////////////////////////////////
// KTX 1 formats whose texels are not a whole number of bytes
////////////////////////////////////////

namespace {

// The bytes of a row of width texels of bits bits, rounded up to a whole
// byte, and the same row padded to 4 bytes as in KTX 1.
ktx_uint64_t
packedRowBytes(ktx_uint64_t width, ktx_uint32_t bits)
{
    return (width * bits + 7) / 8;
}

ktx_uint64_t
ktx1RowBytes(ktx_uint64_t width, ktx_uint32_t bits)
{
    return roundUp(packedRowBytes(width, bits), 4);
}

struct Ktx1RowFormat {
    const char* name;
    ktx_uint32_t glInternalformat;
    ktx_uint32_t bits;      // Bits per texel.
    ktx_uint64_t dataSize;  // Data size of the texture below.
};

} // namespace

// KTX 1 texels were sized as blockSizeInBits / 8 whole bytes: 0 bytes for
// the 1-bit and 4-bit formats, so their textures had no image data at all,
// and 1 and 4 bytes for GL_RGB4 (12 bits) and GL_RGB12 (36 bits), fewer
// than ktxTexture1_SetImageFromMemory copies into each row. A row is now its
// bits rounded up to a whole byte, then padded to 4 bytes. In the first
// level each format's 33-texel rows end within a byte. For each format,
// create a 33x3, 3-level, 2-layer KTX 1 array with storage, check its sizes
// and offsets, set every image from packed rows and check the padded rows,
// then write the texture to memory, load it and check the loaded data.
TEST(ktxTexture1_Create, SizesRowsOfPartialByteTexels) {
    // Bytes per layer, levels 33x3, 16x1 and 8x1, for 2 layers:
    // 1 bit:   (8 * 3 + 4 + 4) * 2;   4 bits:  (20 * 3 + 8 + 4) * 2;
    // 12 bits: (52 * 3 + 24 + 12) * 2; 36 bits: (152 * 3 + 72 + 36) * 2.
    const Ktx1RowFormat formats[] = {
        {"GL_STENCIL_INDEX1", GL_STENCIL_INDEX1, 1, 64},
        {"GL_STENCIL_INDEX4", GL_STENCIL_INDEX4, 4, 144},
        {"GL_PALETTE4_RGB8_OES", GL_PALETTE4_RGB8_OES, 4, 144},
        {"GL_RGB4", GL_RGB4, 12, 384},
        {"GL_RGB12", GL_RGB12, 36, 1128},
    };
    for (const auto& f : formats) {
        SCOPED_TRACE(f.name);
        const LargeTextureCase c = {f.name, f.glInternalformat,
                                    VK_FORMAT_UNDEFINED, 33, 3, 1, 3, 2, 1, 0};
        ktxTextureCreateInfo createInfo = createInfoFor(c);
        ktxTexture1* texture = nullptr;
        auto result = ktxTexture1_Create(&createInfo,
                                         KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                         &texture);
        ktxTexture_unique_ptr texture_raii{ktxTexture(texture),
                                           ktxTexture_Deleter};
        ASSERT_EQ(result, KTX_SUCCESS);

        ktx_uint64_t levelOffset[3];
        ktx_uint64_t dataSize = 0;
        for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
            levelOffset[level] = dataSize;
            dataSize += ktx1RowBytes(std::max(1u, c.width >> level), f.bits)
                        * std::max(1u, c.height >> level) * c.numLayers;
        }
        EXPECT_EQ(dataSize, f.dataSize);
        ASSERT_EQ(ktxTexture_GetDataSize(ktxTexture(texture)), f.dataSize);

        std::vector<ktx_uint8_t> image;
        for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
            SCOPED_TRACE(level);
            const ktx_uint32_t width = std::max(1u, c.width >> level);
            const ktx_uint32_t height = std::max(1u, c.height >> level);
            const ktx_uint64_t packedRow = packedRowBytes(width, f.bits);
            const ktx_uint64_t row = ktx1RowBytes(width, f.bits);

            EXPECT_EQ(ktxTexture_GetRowPitch(ktxTexture(texture), level), row);
            EXPECT_EQ(ktxTexture_calcImageSize(ktxTexture(texture), level,
                                               KTX_FORMAT_VERSION_ONE),
                      row * height);
            EXPECT_EQ(ktxTexture_calcLevelSize(ktxTexture(texture), level,
                                               KTX_FORMAT_VERSION_ONE),
                      row * height * c.numLayers);
            EXPECT_EQ(ktxTexture1_calcLevelOffset(texture, level),
                      levelOffset[level]);
            for (ktx_uint32_t layer = 0; layer < c.numLayers; layer++) {
                SCOPED_TRACE(layer);
                image.resize(packedRow * height);
                for (size_t i = 0; i < image.size(); i++)
                    image[i] = (ktx_uint8_t)(
                        1 + (level * 64 + layer * 32 + i) % 255);
                ASSERT_EQ(ktxTexture_SetImageFromMemory(ktxTexture(texture),
                                                        level, layer, 0,
                                                        image.data(),
                                                        image.size()),
                          KTX_SUCCESS);
                ktx_size_t offset = 0;
                ASSERT_EQ(ktxTexture_GetImageOffset(ktxTexture(texture), level,
                                                    layer, 0, &offset),
                          KTX_SUCCESS);
                EXPECT_EQ(offset, levelOffset[level] + layer * row * height);
                const ktx_uint8_t* data = texture->pData + offset;
                for (ktx_uint32_t y = 0; y < height; y++) {
                    EXPECT_EQ(memcmp(data + y * row,
                                     image.data() + y * packedRow, packedRow),
                              0);
                    for (ktx_uint64_t x = packedRow; x < row; x++)
                        EXPECT_EQ(data[y * row + x], 0);
                }
            }
        }

        ktx_uint8_t* file = nullptr;
        ktx_size_t fileSize = 0;
        ASSERT_EQ(ktxTexture_WriteToMemory(ktxTexture(texture), &file,
                                           &fileSize),
                  KTX_SUCCESS);
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> file_raii{file,
                                                                     std::free};
        ktxTexture1* loaded = nullptr;
        result = ktxTexture1_CreateFromMemory(
            file, fileSize, KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &loaded);
        ktxTexture_unique_ptr loaded_raii{ktxTexture(loaded),
                                          ktxTexture_Deleter};
        ASSERT_EQ(result, KTX_SUCCESS);
        ASSERT_EQ(ktxTexture_GetDataSize(ktxTexture(loaded)), f.dataSize);
        EXPECT_EQ(memcmp(loaded->pData, texture->pData, f.dataSize), 0);
        for (ktx_uint32_t level = 0; level < c.numLevels; level++) {
            SCOPED_TRACE(level);
            EXPECT_EQ(ktxTexture_calcLevelSize(ktxTexture(loaded), level,
                                               KTX_FORMAT_VERSION_ONE),
                      ktxTexture_calcLevelSize(ktxTexture(texture), level,
                                               KTX_FORMAT_VERSION_ONE));
            EXPECT_EQ(ktxTexture1_calcLevelOffset(loaded, level),
                      levelOffset[level]);
        }
    }
}

int main(int argc, char* argv[]) {
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
