/* -*- tab-width: 4; -*- */
/* vi: set sw=2 ts=4 expandtab: */

/**
 * @internal
 * @file
 * @~English
 *
 * @brief Test ktxTexture API functions.
 *
 * @author Mark Callow, github.com/MarkCallow
 */

/*
 * Copyright 2010-2020 Mark Callow, <khronos at callow dot im>.
 * SPDX-License-Identifier: Apache-2.0
 */

#if defined(_WIN32)
  #define _CRT_SECURE_NO_WARNINGS
  #if _MSC_VER < 1900
    #define snprintf _snprintf
  #endif
#endif

// This should be included first to avoid/suppress issues on Windows
#include "platform_utils.h"
#include <version>
#include <filesystem>
#if defined(__cpp_lib_format)
  #include <format>
#else
  // Sigh!! gcc11 does not support std::format though it has a g++20 option.
  // Use {fmt} instead.
  #include <fmt/ostream.h>
#endif
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include "GL/glcorearb.h"
#include "ktx.h"
#include "ktxint.h"
extern "C" {
  #include "memstream.h"
}
#include "texture.h"
#include "texture1.h"
#include "texture2.h"
#include "gtest/gtest.h"
#include "wthelper.h"
#include "vk_format.h"

#define ROUNDING(x) \
        (3 - ((x + KTX_GL_UNPACK_ALIGNMENT-1) % KTX_GL_UNPACK_ALIGNMENT));

#if defined(TestNoMetadata)
extern ktx_bool_t __disableWriterMetadata__;
#endif

namespace {

namespace fs = std::filesystem;
#if defined(__cpp_lib_format)
  using namespace std;
#else
  using namespace fmt;
#endif

fs::path ktxdiffPath;
fs::path ktx2Path;
fs::path tmpGeneratedFilesOutputPath; /*< temporary location for generated files (e.g., ktx2 files
                                         on failure) */

// Recursive function to return the greatest common divisor of a and b.
static uint32_t
gcd(uint32_t a, uint32_t b) {
    if (a == 0)
        return b;
    return gcd(b % a, a);
}

// Function to return the least common multiple of a & 4.
uint32_t
lcm4(uint32_t a)
{
    if (!(a & 0x03))
        return a;  // a is a multiple of 4.
    return (a*4) / gcd(a, 4);
}

// Wraps ktxTexture_Destroy macro into a function so that it can be passed as
// deleter to C++ smart pointers
static void ktxTexture_Deleter(ktxTexture* texture) { ktxTexture_Destroy(texture); }

// Alias long unique_ptr types
typedef std::unique_ptr<ktxTexture, decltype(ktxTexture_Deleter)*> ktxTexture_unique_ptr;
typedef std::unique_ptr<ktxHashList, decltype(ktxHashList_Destroy)*> ktxHashList_unique_ptr;

// Reports that the size of the source is not known, as for a pipe.
static KTX_error_code
getsizeUnknown(ktxStream*, ktx_size_t*)
{
    return KTX_FILE_ISPIPE;
}

// Creates a texture, without loading its image data, from the first
// @p size bytes of @p bytes through a stream whose size is not known, as for
// a pipe. Construction cannot then check the level data against the size of
// the source, so a source without all the image data fails only when the
// data is loaded. The texture owns the stream.
static KTX_error_code
createFromSourceOfUnknownSize(const ktx_uint8_t* bytes, ktx_size_t size,
                              ktxTexture** newTex)
{
    ktxStream stream;
    KTX_error_code result = ktxMemStream_construct_ro(&stream, bytes, size);
    if (result != KTX_SUCCESS)
        return result;
    stream.getsize = getsizeUnknown;
    return ktxTexture_CreateFromStream(&stream, KTX_TEXTURE_CREATE_NO_FLAGS,
                                       newTex);
}


//-------------------------------------------------------
// Helper for base fixture & ktxTexture_WriterTest cases.
//-------------------------------------------------------

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class TextureWriterTestHelper
    : public WriterTestHelper<component_type, numComponents, internalformat> {
  public:
    using typename WriterTestHelper<component_type, numComponents, internalformat>::createFlags;
    using typename WriterTestHelper<component_type, numComponents, internalformat>::createFlagBits;
    using WriterTestHelper<component_type, numComponents, internalformat>::images;
    using WriterTestHelper<component_type, numComponents, internalformat>::imageList;
    using WriterTestHelper<component_type, numComponents, internalformat>::width;
    using WriterTestHelper<component_type, numComponents, internalformat>::height;
    using WriterTestHelper<component_type, numComponents, internalformat>::levelsFromSize;

    TextureWriterTestHelper() {}

    void
    resize(createFlags flags, ktx_uint32_t layers, ktx_uint32_t faces,
           ktx_uint32_t dimensions,
           ktx_uint32_t w, ktx_uint32_t h, ktx_uint32_t d)
    {
        WriterTestHelper<component_type, numComponents, internalformat>::resize(
                                               flags, layers, faces,
                                               dimensions,
                                               w, h, d);
        createInfo.resize(flags, layers, faces,
                          dimensions, w, h, d);
    }

    // Compare images as loaded into a ktxTexture1 object with our image.
    bool
    compareTexture1Images(ktx_uint8_t* pData)
    {
        for (ktx_uint32_t level = 0; level < images.size(); level++) {
            ktx_uint32_t levelWidth = MAX(1, width >> level);
            ktx_uint32_t levelHeight = MAX(1, height >> level);
            ktx_size_t rowBytes = levelWidth * sizeof(component_type) * numComponents;
            ktx_uint32_t rowPadding = ROUNDING(rowBytes);
            ktx_size_t paddedImageBytes = (rowBytes + rowPadding) * levelHeight;
            for (ktx_uint32_t layer = 0; layer < images[0].size(); layer++) {
                for (ktx_uint32_t faceSlice = 0; faceSlice < images[level][layer].size(); faceSlice++) {
                    if (rowPadding == 0) {
                        if (memcmp(images[level][layer][faceSlice].data(), pData,
                                   images[level][layer][faceSlice].size() * sizeof(component_type)))
                            return false;
                        pData += paddedImageBytes;
                    } else {
                        ktx_uint8_t* pImage = (ktx_uint8_t*)images[level][layer][faceSlice].data();
                        for (ktx_uint32_t row = 0; row < levelHeight; row++) {
                            if (memcmp(pImage, pData, rowBytes))
                                return false;
                            pImage += rowBytes;
                            pData += rowBytes + rowPadding;
                        }
                    }
                }
            }
        }
        return true;
    }

    // Compare images as loaded into a ktxTexture2 object with our image.
    bool
    compareTexture2Images(ktx_uint8_t* pData)
    {
        for (ktx_int32_t level = (ktx_int32_t)images.size() - 1; level >= 0; level--) {
            ktx_uint32_t levelWidth = MAX(1, width >> level);
            ktx_uint32_t levelHeight = MAX(1, height >> level);
            ktx_uint32_t texelBlockSize = sizeof(component_type) * numComponents;
            ktx_uint32_t requiredLevelAlignment = lcm4(texelBlockSize);
            ktx_size_t rowBytes = levelWidth * texelBlockSize;
            ktx_size_t imageBytes = rowBytes * levelHeight;
            for (ktx_uint32_t layer = 0; layer < images[0].size(); layer++) {
                for (ktx_uint32_t faceSlice = 0; faceSlice < images[level][layer].size(); faceSlice++) {
                    if (memcmp(images[level][layer][faceSlice].data(), pData,
                               images[level][layer][faceSlice].size() * sizeof(component_type)))
                        return false;
                    pData += imageBytes;
                }
            }
            pData += _KTX_PADN_LEN(requiredLevelAlignment, imageBytes);
        }
        return true;
    }

    KTX_error_code
    copyImagesToTexture(ktxTexture1* texture) {
        KTX_error_code result = KTX_SUCCESS;

        for (ktx_uint32_t level = 0; level < images.size(); level++) {
            for (ktx_uint32_t layer = 0; layer < images[level].size(); layer++) {
                for (ktx_uint32_t faceSlice = 0; faceSlice < images[level][layer].size(); faceSlice++) {
                    ktx_size_t imageBytes = images[level][layer][faceSlice].size() * sizeof(component_type);
                    ktx_uint8_t* imageDataPtr = (ktx_uint8_t*)(images[level][layer][faceSlice].data());
                    result = ktxTexture1_SetImageFromMemory(texture,
                                                            level, layer,
                                                            faceSlice,
                                                            imageDataPtr,
                                                            imageBytes);
                   if (result != KTX_SUCCESS)
                       break;
                }
            }
        }
        return result;
    }

    class createInfo : public ktxTextureCreateInfo {
      public:
        createInfo() {
            glInternalformat = internalformat;
        }

        void resize(createFlags flags,
                    ktx_uint32_t layers, ktx_uint32_t faces,
                    ktx_uint32_t dimensions, ktx_uint32_t w,
                    ktx_uint32_t h, ktx_uint32_t d)
        {
            baseWidth = w;
            baseHeight = h;
            baseDepth = d;
            this->numDimensions = dimensions;
            generateMipmaps = flags & createFlagBits::eGenerateMipmaps
                              ? KTX_TRUE : KTX_FALSE;
            isArray = flags & createFlagBits::eArray ? KTX_TRUE : KTX_FALSE;
            this->numFaces = faces;
            this->numLayers = layers;
            numLevels = flags & createFlagBits::eMipmapped
                        ? levelsFromSize(w, h, d) : 1;
        };
    } createInfo;

};

const ktx_uint8_t ktxId[12] = KTX_IDENTIFIER_REF;
const ktx_uint8_t ktxId2[12] = KTX2_IDENTIFIER_REF;

///////////////////////////////////////////////////////////
// Test fixtures
///////////////////////////////////////////////////////////

//----------------------------------------------------
// Base fixture for ktxTexture and related test cases.
//----------------------------------------------------

typedef TextureWriterTestHelper<GLubyte, 4, GL_RGBA8>::createFlagBits createFlagBits;

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTextureTestBase : public ::testing::Test {
  protected:
    ktxTextureTestBase(ktxFormatVersionEnum fv) : pixelSize(16)
    {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        ktxTexture* texture = nullptr;
        helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 16, 16, 1);
        // Create a KTX file in memory for testing.

        KTX_error_code errorCode;

        iterCbCalls = 0;

        mipLevels = helper.numLevels;

        // Create the in-memory KTX file

        if (fv == KTX_FORMAT_VERSION_ONE) {
           kvDataLen = helper.kvDataLen;
           kvData = helper.kvData.get();
           // temporary pointer because we cannot set the unique_ptr directly
           errorCode = ktxTexture1_Create(&texinfo,
                                           KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                           (ktxTexture1**)&texture);
           texture_raii.reset(texture);
        } else {
            kvDataLen = helper.kvDataLenWriter_ktx2;
            kvData = helper.kvDataWriter_ktx2.get();
            texinfo.vkFormat
                = vkGetFormatFromOpenGLInternalFormat(texinfo.glInternalformat,
                                                      KTX_MAP_RGBA_ASTC_TO_HDR);
            errorCode = ktxTexture2_Create(&texinfo,
                                           KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                           (ktxTexture2**)&texture);
            texture_raii.reset(texture);
            // Create a copy otherwise ktxTexture will take ownership of the pointer and release it
            ktxHashList_ConstructCopy(&texture->kvDataHead, *helper.kvHash_ktx2);
        }
        if (KTX_SUCCESS != errorCode) {
            ADD_FAILURE() << "ktxTexture"
                          << (fv == KTX_FORMAT_VERSION_ONE ? "1" : "2")
                          << "_Create failed: "
                          << ktxErrorString(errorCode);
            return;
        }

        // Don't use the above helper.copyImagesToTexture because that is used
        // by various test cases which will compare their results against this.
        // A different code path here provides a small extra correctness check.
        std::vector<wthImageInfo>::const_iterator it = images.begin();
        for (ktx_uint32_t level = 0; level < texinfo.numLevels; level++) {
            ktx_uint32_t levelDepth = MAX(1, texinfo.baseDepth >> level);
            for (ktx_uint32_t layer = 0; layer < texinfo.numLayers; layer++) {
                ktx_uint32_t numImages = texinfo.numFaces == 6
                                       ? texinfo.numFaces : levelDepth;
                for (ktx_uint32_t faceSlice = 0; faceSlice < numImages; faceSlice++) {
                    ktxTexture_SetImageFromMemory(texture,
                                                  level, layer, faceSlice,
                                                  it->data, it->size);
                }
            }
            it++;
        }

        paddedImageDataSize = texture->dataSize;
        texture->kvData = kvData;
        texture->kvDataLen = kvDataLen;

        ktx_uint8_t* pKtxMemFile = nullptr;
        errorCode = ktxTexture_WriteToMemory(texture, &pKtxMemFile,
                                             &ktxMemFileLen);
        ktxMemFile.reset(pKtxMemFile);
        if (KTX_SUCCESS != errorCode) {
            ADD_FAILURE() << "ktxTexture_WriteToMemory failed: "
                          << ktxErrorString(errorCode);
        }

        // Assign NULL otherwise ktxTexture will release these resources that it
        // shouldn't own and that we still need!
        texture->kvData = NULL;
        texture->kvDataLen = 0;
    }

    KTX_error_code
    iterCallback(int miplevel, int /*face*/,
                 int width, int /*height*/, int /*depth*/,
                 ktx_uint64_t faceLodSize,
                 void* pixels)
    {
        int expectedWidth = pixelSize >> miplevel;
        EXPECT_EQ(width, expectedWidth);
        EXPECT_EQ(faceLodSize, (uint64_t)(expectedWidth * expectedWidth * 4));
        EXPECT_EQ(memcmp(pixels, images[miplevel].data, images[miplevel].size),
                  0);
        iterCbCalls++;
        return KTX_SUCCESS;
    }

    static KTX_error_code
    iterCallback(int miplevel, int face,
                  int width, int height, int depth,
                  ktx_uint64_t faceLodSize,
                  void* pixels, void* userdata)
    {
        ktxTextureTestBase* fixture = (ktxTextureTestBase*)userdata;
        return fixture->iterCallback(miplevel, face, width, height, depth,
                                     faceLodSize, pixels);
    }

    TextureWriterTestHelper<component_type, numComponents, internalformat> helper;
    wthTexInfo& texinfo = helper.texinfo;
    ktxTextureCreateInfo& createInfo = helper.createInfo;

    ktx_uint8_t* kvData = nullptr;  /* non-owning ptr */
    unsigned int kvDataLen;

    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile {nullptr, std::free};
    ktx_size_t ktxMemFileLen;
    const int pixelSize;
    unsigned int mipLevels;
    unsigned int iterCbCalls;

    ktx_size_t paddedImageDataSize;
    ktx_size_t& imageDataSize = helper.imageDataSize;
    std::vector< std::vector < std::vector < std::vector<component_type>  > > >& imageData = helper.images;

    std::vector<wthImageInfo>& images = helper.imageList;
};

class ktxTexture1TestBase : public ktxTextureTestBase<GLubyte, 4, GL_RGBA8> {
  protected:
    ktxTexture1TestBase() : ktxTextureTestBase(KTX_FORMAT_VERSION_ONE) { }

    bool
    compareTexture(ktxTexture1* texture)
    {
        if (texture->glInternalformat != texinfo.glInternalformat)
            return false;
        if (texture->glBaseInternalformat != texinfo.glBaseInternalformat)
            return false;
        if (texture->glFormat != texinfo.glFormat)
            return false;
        if (texture->glType != texinfo.glType)
            return false;
        if (ktxTexture1_glTypeSize(texture) != texinfo.glTypeSize)
            return false;
        if (texture->baseWidth != texinfo.baseWidth)
            return false;
        if (texinfo.baseHeight == 0) {
            if (texture->baseHeight != 1)
                return false;
        } else if (texture->baseHeight != texinfo.baseHeight)
            return false;
        if (texinfo.baseDepth == 0) {
            if (texture->baseDepth != 1)
                return false;
        } else if (texture->baseDepth != texinfo.baseDepth)
            return false;
        if (texture->numFaces != texinfo.numFaces)
            return false;
        if (texture->numLevels != texinfo.numLevels)
            return false;
        return true;
    }
};


template<typename component_type,
         ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTexture2TestBase : public ktxTextureTestBase<component_type,
                                                      numComponents,
                                                      internalformat>
{
  protected:
    using ktxTextureTestBase<component_type, numComponents, internalformat>::helper;
    using ktxTextureTestBase<component_type, numComponents, internalformat>::texinfo;

    ktxTexture2TestBase() : ktxTextureTestBase<component_type, numComponents, internalformat>(KTX_FORMAT_VERSION_TWO) { }

    bool
    compareTexture(ktxTexture2* texture)
    {
        if (texture->vkFormat != (uint32_t)vkGetFormatFromOpenGLInternalFormat(helper.texinfo.glInternalformat, KTX_MAP_RGBA_ASTC_TO_HDR))
            return false;
        if (texture->baseWidth != texinfo.baseWidth)
            return false;
        if (texinfo.baseHeight == 0) {
            if (texture->baseHeight != 1)
                return false;
        } else if (texture->baseHeight != texinfo.baseHeight)
            return false;
        if (texinfo.baseDepth == 0) {
            if (texture->baseDepth != 1)
                return false;
        } else if (texture->baseDepth != texinfo.baseDepth)
            return false;
        if (texture->numFaces != texinfo.numFaces)
            return false;
        if (texture->numLevels != texinfo.numLevels)
            return false;
        return true;
    }
};

class ktxTexture2_CreateTest : public ::testing::Test {
  protected:
    ktx_error_code_e create(VkFormat format,
                          ktx_uint32_t width = 16u,
                          ktx_uint32_t height = 16u,
                          ktx_uint32_t depth = 1u,
                          ktx_uint32_t dimensions = 2u,
                          ktx_uint32_t levels = 1u,
                          ktx_uint32_t layers = 1u,
                          ktx_uint32_t faces = 1u,
                          bool isArray = false,
                          bool generateMipmaps = false)
    {
        ktxTextureCreateInfo createInfo;
            createInfo.vkFormat = format;
            createInfo.baseWidth = width;
            createInfo.baseHeight = height;
            createInfo.baseDepth = depth;
            createInfo.numDimensions = dimensions;
            createInfo.numLevels = levels;
            createInfo.numLayers = layers;
            createInfo.numFaces = faces;
            createInfo.isArray = isArray;
            createInfo.generateMipmaps = generateMipmaps;

        ktxTexture2* pTexture = nullptr;
        auto result = ktxTexture2_Create(&createInfo,
                                  KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                  &pTexture);
        texture.reset((ktxTexture*)pTexture);
        return result;
    }

    ktxTexture_unique_ptr texture{nullptr, ktxTexture_Deleter};
};

//----------------------------------------------------
// Template for base fixture for ktxTextureWrite tests.
//----------------------------------------------------

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTexture1WriteTestBase : public ::testing::Test {
  public:
    using createFlags = typename WriterTestHelper<component_type, numComponents, internalformat>::createFlags;
    ktxTexture1WriteTestBase() { }

    void runTest(bool writeMetadata) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile_raii {nullptr, std::free};
        KTX_error_code result;
        ktx_size_t ktxMemFileLen;
        ktx_uint8_t* filePtr;

        ktxTexture1* texture = nullptr;
        result = ktxTexture1_Create(&helper.createInfo,
                                   KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                   &texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                     << ktxErrorString(result);

        if (writeMetadata)
            ktxHashList_AddKVPair(&texture->kvDataHead, KTX_ORIENTATION_KEY,
                                  (unsigned int)strlen(helper.orientation) + 1,
                                  helper.orientation);

        result = helper.copyImagesToTexture(texture);
        ASSERT_TRUE(result == KTX_SUCCESS);

        EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);

        ktx_uint8_t* ktxMemFile = nullptr;
        result = ktxTexture1_WriteToMemory(texture, &ktxMemFile, &ktxMemFileLen);
        ktxMemFile_raii.reset(ktxMemFile);

        ASSERT_TRUE(result == KTX_SUCCESS) << "ktxTexture_WriteToMemory failed: "
                                           << ktxErrorString(result);
        EXPECT_EQ(memcmp(ktxMemFile, ktxId, sizeof(ktxId)), 0);
        EXPECT_EQ(helper.texinfo.compare((KTX_header*)ktxMemFile), true);

        // Check the metadata.
        filePtr = ktxMemFile + sizeof(KTX_header);
        if (writeMetadata) {
            EXPECT_EQ(memcmp(filePtr, helper.kvData.get(), helper.kvDataLen), 0);
            filePtr += helper.kvDataLen;
        }
        // Check data pointer is properly aligned.
        EXPECT_EQ((intptr_t)filePtr & 0x3, 0);
        EXPECT_EQ(helper.compareRawImages(filePtr), true);
    }

    TextureWriterTestHelper<component_type, numComponents, internalformat> helper;
};

//---------------------------
// Actual test fixtures
//---------------------------

class ktxTexture_CreateTest : public ktxTexture1TestBase { };
class ktxTexture1_CreateTest : public ktxTexture1TestBase { };
class ktxTexture_KVDataTest : public ktxTexture1TestBase { };
class ktxTexture1_IterateLoadLevelFacesTest : public ktxTexture1TestBase { };
class ktxTexture1_IterateLevelFacesTest : public ktxTexture1TestBase { };
class ktxTexture1_LoadImageDataTest : public ktxTexture1TestBase { };

class ktxTexture1WriteTestRGBA8 : public ktxTexture1WriteTestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture1WriteTestRGB8 : public ktxTexture1WriteTestBase<GLubyte, 3, GL_RGB8> { };
class ktxTexture1WriteTestRG16 : public ktxTexture1WriteTestBase<GLushort, 2, GL_RG16> { };

class ktxTexture2_IterateLoadLevelFacesTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8>  { };
class ktxTexture2_IterateLevelFacesTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8>  { };
class ktxTexture2_IterateLevelsTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture2_LoadImageDataTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture2_CreateCopyTest: public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture2_CreateCopySupercompressedTest
    : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8>,
      public ::testing::WithParamInterface<ktxSupercmpScheme> { };

/////////////////////////////////////////
// ktxTexture_Create tests
////////////////////////////////////////

TEST_F(ktxTexture1_CreateTest, InvalidValueOnNullParams) {
    ktxTexture* texture = nullptr;

    EXPECT_EQ(ktxTexture_CreateFromStdioStream(0, 0, &texture),
              KTX_INVALID_VALUE);
    EXPECT_EQ(ktxTexture_CreateFromNamedFile(0, 0, &texture),
              KTX_INVALID_VALUE);
    EXPECT_EQ(ktxTexture_CreateFromMemory(0, 0, 0, &texture),
              KTX_INVALID_VALUE);
    //EXPECT_EQ(ktxTexture_CreateFromStdioStream(0, 0, 0),
    //          KTX_INVALID_VALUE);
    EXPECT_EQ(ktxTexture_CreateFromNamedFile("foo", 0, 0),
              KTX_INVALID_VALUE);
    EXPECT_EQ(ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen, 0, 0),
              KTX_INVALID_VALUE);
}

TEST_F(ktxTexture_CreateTest, ConstructFromMemory) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0, &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        EXPECT_EQ(texture->classId, ktxTexture1_c);
        EXPECT_EQ(compareTexture((ktxTexture1*)texture), true);
        EXPECT_EQ(texture->isCompressed, KTX_FALSE);
        EXPECT_EQ(texture->generateMipmaps, KTX_FALSE);
        EXPECT_EQ(texture->numDimensions, 2U);
        EXPECT_EQ(texture->numLayers, 1U);
        EXPECT_EQ(texture->isArray, KTX_FALSE);
    }
}

TEST_F(ktxTexture1_CreateTest, ConstructFromMemory) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture1* texture = nullptr;
        result = ktxTexture1_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0, &texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        EXPECT_EQ(compareTexture(texture), true);
        EXPECT_EQ(texture->isCompressed, KTX_FALSE);
        EXPECT_EQ(texture->generateMipmaps, KTX_FALSE);
        EXPECT_EQ(texture->numDimensions, 2U);
        EXPECT_EQ(texture->numLayers, 1U);
        EXPECT_EQ(texture->isArray, KTX_FALSE);
    }
}

TEST_F(ktxTexture1_CreateTest, CreateEmpty) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    ktxTexture1* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &texture);
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
}

TEST_F(ktxTexture1_CreateTest, InvalidValueTooManyMipLevels) {
    ktxTexture1* texture = nullptr;
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};

    createInfo.numLevels += 1;

    auto result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE, &texture);
    // In case this expected-to-fail Create succeeds, memory should still be cleaned up
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_INVALID_OPERATION);
}

TEST_F(ktxTexture1_CreateTest, InvalidOpOnSetImagesNoStorage) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    ktxTexture1* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                               &texture);
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);

    // Type RGBA UNSIGNED_BYTE -> *4
    ktx_size_t imageBytes = imageData[0].size() * 4;
    ktx_uint8_t* imageDataPtr = (ktx_uint8_t*)(&imageData[0].front());
    // Allocate the image data and initialize it to a color.
    EXPECT_EQ(ktxTexture1_SetImageFromMemory(texture, 0, 0, 0,
                                             imageDataPtr,
                                             imageBytes),
              KTX_INVALID_OPERATION);
    ASSERT_TRUE(result == KTX_SUCCESS);
}

TEST_F(ktxTexture1_CreateTest, CreateEmptyAndSetImages) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    ktxTexture1* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                &texture);
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);

    result = helper.copyImagesToTexture(texture);
    ASSERT_TRUE(result == KTX_SUCCESS);
    // imageData is an RGBA texture so no rounding is necessary and we can
    // use this simple comparison.
    EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);
}

TEST_F(ktxTexture1_CreateTest, CreateEmptySetImagesWriteToMemory) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> testMemFile {nullptr, std::free};
    KTX_error_code result;
    ktx_size_t testMemFileLen;
    char orientation[10];

    ktxTexture1* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                &texture);
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);

    snprintf(orientation, sizeof(orientation), KTX_ORIENTATION2_FMT,
             'r', 'd');
    ktxHashList_AddKVPair(&texture->kvDataHead, KTX_ORIENTATION_KEY,
                          (unsigned int)strlen(orientation) + 1,
                          orientation);
    result = helper.copyImagesToTexture(texture);
    ASSERT_TRUE(result == KTX_SUCCESS);
    EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);

    ktx_uint8_t* pTestMemFile = nullptr;
    EXPECT_EQ(ktxTexture1_WriteToMemory(texture, &pTestMemFile, &testMemFileLen),
              KTX_SUCCESS);
    testMemFile.reset(pTestMemFile);
    EXPECT_EQ(testMemFileLen, ktxMemFileLen);
    EXPECT_EQ(memcmp(testMemFile.get(), ktxMemFile.get(), ktxMemFileLen), 0);
}

/////////////////////////////////////////
// ktxTexture2_Create tests
////////////////////////////////////////

TEST_F(ktxTexture2_CreateTest, E5B9G9R9) {
    ktx_error_code_e result = create(VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);
    EXPECT_EQ(result, KTX_SUCCESS);
}

/////////////////////////////////////////
// ktxTexture_KVData tests
////////////////////////////////////////

TEST_F(ktxTexture_KVDataTest, KVDataDeserialized) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->kvData == NULL) << "Raw KVData should not be loaded";
        ASSERT_TRUE(texture->kvDataHead != NULL) << "KVData not deserialized";

        char* pValue;
        ktx_uint32_t valueLen;
        char s, t;
        result = ktxHashList_FindValue(&texture->kvDataHead,
                                       KTX_ORIENTATION_KEY,
                                       &valueLen, (void**)&pValue);
        EXPECT_EQ(result, KTX_SUCCESS);
        EXPECT_EQ(sscanf(pValue, /*valueLen,*/ KTX_ORIENTATION2_FMT, &s, &t), 2);
        EXPECT_EQ(s,'r');
        EXPECT_EQ(t, 'd');
    }
}

TEST_F(ktxTexture_KVDataTest, LoadRawKVData) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_RAW_KVDATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
        << ktxErrorString(result);
        ASSERT_TRUE(texture->kvData != NULL) << "Raw KVData not loaded";
        ASSERT_TRUE(texture->kvDataHead == NULL) << "KVData should not be deserialized";
        EXPECT_EQ(texture->kvDataLen, kvDataLen) << "Length of KV data incorrect";
        EXPECT_EQ(memcmp(texture->kvData, kvData, kvDataLen), 0);
    }
}

TEST_F(ktxTexture_KVDataTest, SkipKVData) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_SKIP_KVDATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->kvData == NULL) << "Raw KVData should not be loaded";
        ASSERT_TRUE(texture->kvDataHead == NULL) << "KVData should not be deserialized";
    }
}

/////////////////////////////////////////
// ktxTexture_IterateLoadLevelFaces tests
////////////////////////////////////////

TEST_F(ktxTexture1_IterateLoadLevelFacesTest, InvalidValueOnNullCallback) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture1_IterateLoadLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0, &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(ktxTexture_IterateLoadLevelFaces(texture, 0, fixture),
                  KTX_INVALID_VALUE);
    }
}

TEST_F(ktxTexture1_IterateLoadLevelFacesTest, InvalidOpWhenDataAlreadyLoaded) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture1_IterateLoadLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(ktxTexture_IterateLoadLevelFaces(texture, iterCallback, fixture),
                  KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture1_IterateLoadLevelFacesTest, IterateImages) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture1_IterateLoadLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0, &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(ktxTexture_IterateLoadLevelFaces(texture, iterCallback, fixture),
                  KTX_SUCCESS);
        EXPECT_EQ(iterCbCalls, mipLevels)
                  << "No. of calls to iterCallback differs from number of mip levels";
    }
}

/////////////////////////////////////////
// ktxTexture2_IterateLoadLevelFaces supercompression tests
////////////////////////////////////////

// ktxTexture2_IterateLoadLevelFaces was incorrectly handling retrieval
// of the inflated size from ktxUncompressZLIBInt leading to failure of a
// check that the size matches the uncompressedByteLengh of the level in
// the level index. This test is to prevent regressions.

// A one byte level deflates to more than one byte so the compressed and
// inflated lengths differ.
struct supercompressionIterCbData {
    unsigned int calls;
    int miplevel, face, width, height, depth;
    ktx_uint64_t faceLodSize;
    ktx_uint8_t pixel;
};

static KTX_error_code
supercompressionIterCallback(int miplevel, int face,
                             int width, int height, int depth,
                             ktx_uint64_t faceLodSize,
                             void* pixels, void* userdata)
{
    supercompressionIterCbData* data = (supercompressionIterCbData*)userdata;
    data->calls++;
    data->miplevel = miplevel;
    data->face = face;
    data->width = width;
    data->height = height;
    data->depth = depth;
    data->faceLodSize = faceLodSize;
    data->pixel = *(ktx_uint8_t*)pixels;
    return KTX_SUCCESS;
}

TEST(ktxTexture2_IterateLoadLevelFacesZLIB, IterateImage) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture2* texture = nullptr;
    KTX_error_code result;
    ktxTextureCreateInfo createInfo;
    ktx_uint8_t pixel = 7;

    createInfo.glInternalformat = 0;
    createInfo.vkFormat = VK_FORMAT_R8_UNORM;
    createInfo.pDfd = nullptr;
    createInfo.baseWidth = 1;
    createInfo.baseHeight = 1;
    createInfo.baseDepth = 1;
    createInfo.numDimensions = 2;
    createInfo.numLevels = 1;
    createInfo.numLayers = 1;
    createInfo.numFaces = 1;
    createInfo.isArray = KTX_FALSE;
    createInfo.generateMipmaps = KTX_FALSE;

    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_Create failed: "
                                   << ktxErrorString(result);
    result = ktxTexture_SetImageFromMemory(ktxTexture(texture), 0, 0, 0,
                                           &pixel, 1);
    ASSERT_EQ(result, KTX_SUCCESS);
    result = ktxTexture2_DeflateZLIB(texture, 9);
    ASSERT_EQ(result, KTX_SUCCESS);

    ktx_uint8_t* pKtxMemFile;
    ktx_size_t ktxMemFileLen;
    result = ktxTexture2_WriteToMemory(texture, &pKtxMemFile, &ktxMemFileLen);
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_WriteToMemory failed: "
                                   << ktxErrorString(result);
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile {pKtxMemFile, std::free};

    // Control: a normal load inflates the level.
    texture = nullptr;
    result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                          KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                          &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_CreateFromMemory failed: "
                                   << ktxErrorString(result);
    ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
    EXPECT_EQ(texture->pData[0], pixel);

    texture = nullptr;
    result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                          KTX_TEXTURE_CREATE_NO_FLAGS,
                                          &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_CreateFromMemory failed: "
                                   << ktxErrorString(result);
    ASSERT_EQ(texture->supercompressionScheme, KTX_SS_ZLIB);

    supercompressionIterCbData data{};
    result = ktxTexture_IterateLoadLevelFaces(ktxTexture(texture),
                                              supercompressionIterCallback, &data);
    EXPECT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
    ASSERT_EQ(data.calls, 1u);
    EXPECT_EQ(data.miplevel, 0);
    EXPECT_EQ(data.face, 0);
    EXPECT_EQ(data.width, 1);
    EXPECT_EQ(data.height, 1);
    EXPECT_EQ(data.depth, 1);
    EXPECT_EQ(data.faceLodSize, 1u);
    EXPECT_EQ(data.pixel, pixel);
}

TEST(ktxTexture2_IterateLoadLevelFacesZstd, IterateImage) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture2* texture = nullptr;
    KTX_error_code result;
    ktxTextureCreateInfo createInfo;
    ktx_uint8_t pixel = 7;

    createInfo.glInternalformat = 0;
    createInfo.vkFormat = VK_FORMAT_R8_UNORM;
    createInfo.pDfd = nullptr;
    createInfo.baseWidth = 1;
    createInfo.baseHeight = 1;
    createInfo.baseDepth = 1;
    createInfo.numDimensions = 2;
    createInfo.numLevels = 1;
    createInfo.numLayers = 1;
    createInfo.numFaces = 1;
    createInfo.isArray = KTX_FALSE;
    createInfo.generateMipmaps = KTX_FALSE;

    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_Create failed: "
                                   << ktxErrorString(result);
    result = ktxTexture_SetImageFromMemory(ktxTexture(texture), 0, 0, 0,
                                           &pixel, 1);
    ASSERT_EQ(result, KTX_SUCCESS);
    result = ktxTexture2_DeflateZstd(texture, 3);
    ASSERT_EQ(result, KTX_SUCCESS);

    ktx_uint8_t* pKtxMemFile;
    ktx_size_t ktxMemFileLen;
    result = ktxTexture2_WriteToMemory(texture, &pKtxMemFile, &ktxMemFileLen);
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_WriteToMemory failed: "
                                   << ktxErrorString(result);
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile {pKtxMemFile, std::free};

    // Control: a normal load inflates the level.
    texture = nullptr;
    result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                          KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                          &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_CreateFromMemory failed: "
                                   << ktxErrorString(result);
    ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
    EXPECT_EQ(texture->pData[0], pixel);

    texture = nullptr;
    result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                          KTX_TEXTURE_CREATE_NO_FLAGS,
                                          &texture);
    texture_raii.reset(ktxTexture(texture));
    ASSERT_EQ(result, KTX_SUCCESS) << "ktxTexture2_CreateFromMemory failed: "
                                   << ktxErrorString(result);
    ASSERT_EQ(texture->supercompressionScheme, KTX_SS_ZSTD);

    supercompressionIterCbData data{};
    result = ktxTexture_IterateLoadLevelFaces(ktxTexture(texture),
                                              supercompressionIterCallback, &data);
    EXPECT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
    ASSERT_EQ(data.calls, 1u);
    EXPECT_EQ(data.miplevel, 0);
    EXPECT_EQ(data.face, 0);
    EXPECT_EQ(data.width, 1);
    EXPECT_EQ(data.height, 1);
    EXPECT_EQ(data.depth, 1);
    EXPECT_EQ(data.faceLodSize, 1u);
    EXPECT_EQ(data.pixel, pixel);
}

/////////////////////////////////////////
// ktxTexture_IterateLevelFaces tests
////////////////////////////////////////

TEST_F(ktxTexture1_IterateLevelFacesTest, InvalidValueOnNullCallback) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture1_IterateLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(ktxTexture_IterateLevelFaces(texture, 0, fixture),
                  KTX_INVALID_VALUE);
    }
}

TEST_F(ktxTexture1_IterateLevelFacesTest, IterateImages) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture1_IterateLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(ktxTexture_IterateLevelFaces(texture, iterCallback, fixture),
                  KTX_SUCCESS);
        EXPECT_EQ(iterCbCalls, mipLevels)
                  << "No. of calls to iterCallback differs from number of mip levels";
    }
}

TEST_F(ktxTexture2_IterateLevelFacesTest, InvalidValueOnNullCallback) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture2_IterateLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(ktxTexture_IterateLevelFaces(texture, 0, fixture),
                  KTX_INVALID_VALUE);
    }
}

TEST_F(ktxTexture2_IterateLevelFacesTest, IterateImages) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture2_IterateLevelFacesTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(ktxTexture_IterateLevelFaces(texture, iterCallback, fixture),
                  KTX_SUCCESS);
        EXPECT_EQ(iterCbCalls, mipLevels)
                  << "No. of calls to iterCallback differs from number of mip levels";
    }
}

/////////////////////////////////////////
// ktxTexture_IterateLevels tests
////////////////////////////////////////

TEST_F(ktxTexture2_IterateLevelsTest, InvalidValueOnNullCallback) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture2_IterateLevelsTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(ktxTexture_IterateLevels(texture, 0, fixture),
                  KTX_INVALID_VALUE);
    }
}

TEST_F(ktxTexture2_IterateLevelsTest, IterateLevels) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxTexture2_IterateLevelsTest* fixture = this;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(ktxTexture_IterateLevelFaces(texture, iterCallback, fixture),
                  KTX_SUCCESS);
        EXPECT_EQ(iterCbCalls, mipLevels)
                  << "No. of calls to iterCallback differs from number of mip levels";
    }
}

/////////////////////////////////////////
// ktxTexture_LoadImageData tests
////////////////////////////////////////

TEST_F(ktxTexture1_LoadImageDataTest, InvalidOpWhenDataAlreadyLoaded) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture1_LoadImageDataTest, InvalidOpWhenDataAlreadyLoadedToExternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData == NULL) << "Image data must not be loaded";
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_SUCCESS);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture1_LoadImageDataTest, LoadImageDataInternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(paddedImageDataSize, ktxTexture_GetDataSize(texture));
        EXPECT_EQ(helper.compareTexture1Images(ktxTexture_GetData(texture)), true);
    }
}

TEST_F(ktxTexture1_LoadImageDataTest, LoadImageDataExternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_SUCCESS);
        EXPECT_EQ(paddedImageDataSize, ktxTexture_GetDataSize(texture));
        EXPECT_EQ(helper.compareTexture1Images(buf.get()), true);
    }
}

TEST_F(ktxTexture2_LoadImageDataTest, InvalidOpWhenDataAlreadyLoaded) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture2_LoadImageDataTest, InvalidOpWhenDataAlreadyLoadedToExternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData == NULL) << "Image data must not be loaded";
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_SUCCESS);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture2_LoadImageDataTest, LoadImageDataInternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";
        EXPECT_EQ(paddedImageDataSize, ktxTexture_GetDataSize(texture));
        EXPECT_EQ(helper.compareTexture2Images(ktxTexture_GetData(texture)), true);
    }
}

TEST_F(ktxTexture2_LoadImageDataTest, LoadImageDataExternal) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        ktxTexture* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        auto buf = std::make_unique<ktx_uint8_t[]>(paddedImageDataSize);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, buf.get(), paddedImageDataSize),
                  KTX_SUCCESS);
        EXPECT_EQ(paddedImageDataSize, ktxTexture_GetDataSize(texture));
        EXPECT_EQ(helper.compareTexture2Images(buf.get()), true);
    }
}

TEST(ktxTexture2_GetDataSizeUncompressed, CompareWithGetDataSizeAfterInflate) {
    KTX_error_code result;
    fs::path missing_alpha_slice = ktx2Path;
    missing_alpha_slice.replace_filename(u8"invalid_zstd_level0_padding.ktx2");

    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture2* texture = nullptr;

    result = ktxTexture2_CreateFromNamedFile(
        reinterpret_cast<const char*>(missing_alpha_slice.u8string().c_str()),
        KTX_TEXTURE_CREATE_NO_FLAGS, &texture);
    texture_raii.reset((ktxTexture*)texture);

    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture2_CreateFromNamedFile failed: "
                                 << ktxErrorString(result);

    const ktx_size_t reported_uncompressed_size = ktxTexture2_GetDataSizeUncompressed(texture);

    result = ktxTexture2_LoadImageData(texture, NULL, 0);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

    ASSERT_EQ(reported_uncompressed_size, texture->dataSize);
}

TEST_F(ktxTexture2_LoadImageDataTest, FailedLoadLeavesNoImageData) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != NULL) {
        // Without its last byte the source does not have all the image data.
        ktxTexture* texture = nullptr;
        result = createFromSourceOfUnknownSize(ktxMemFile.get(),
                                               ktxMemFileLen - 1, &texture);
        texture_raii.reset(texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromStream failed: "
                                     << ktxErrorString(result);
        EXPECT_EQ(ktxTexture_LoadImageData(texture, NULL, 0),
                  KTX_FILE_UNEXPECTED_EOF);
        EXPECT_TRUE(texture->pData == NULL);
        // The load fails the same way when tried again.
        EXPECT_EQ(ktxTexture_LoadImageData(texture, NULL, 0),
                  KTX_FILE_UNEXPECTED_EOF);
        EXPECT_TRUE(texture->pData == NULL);
    }
}

/////////////////////////////////////////
// ktxTexture2 invalid creation params tests.
////////////////////////////////////////

TEST(ktxTexture2_invalidCreateInfoParams, InvalidWidth) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    // If you don't initialize this to nullptr/0/NULL, you will (probably) get
    // segfault when you enable optimizations (i.e., Release build). For Debug
    // builds, leaving this uninitialized doesn't seem to cause any issues.
    ktxTexture2* texture = nullptr;
    KTX_error_code result;
    ktxTextureCreateInfo createInfo;
    createInfo.glInternalformat = 0;
    createInfo.vkFormat = VK_FORMAT_R8G8B8A8_SRGB;
    createInfo.pDfd = nullptr;
    createInfo.baseWidth = 0;  //< Invalid width
    createInfo.baseHeight = 1;
    createInfo.baseDepth = 1;
    createInfo.numDimensions = 2;
    createInfo.numLevels = 1;
    createInfo.numLayers = 1;
    createInfo.numFaces = 1;
    createInfo.isArray = KTX_FALSE;
    createInfo.generateMipmaps = KTX_FALSE;
    // This will fail but should never leak resources when failing because it
    // will NOT set the provided pointer to anything. All libktx functions that
    // allocate resources on success are expected to cleanup said resources on
    // failure.
    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE, &texture);
    texture_raii.reset(ktxTexture(texture));
    EXPECT_EQ(result, KTX_INVALID_VALUE);
}

TEST(ktxTexture_Create, RejectsMipLevelCountBeyondBitWidth) {
    ktxTextureCreateInfo createInfo = {};
    createInfo.glInternalformat = GL_RGBA8;
    createInfo.vkFormat = VK_FORMAT_R8G8B8A8_UNORM;
    createInfo.baseWidth = 16;
    createInfo.baseHeight = 16;
    createInfo.baseDepth = 1;
    createInfo.numDimensions = 2;
    createInfo.numLayers = 1;
    createInfo.numFaces = 1;
    for (ktx_uint32_t count : {33u, UINT32_MAX}) {
        SCOPED_TRACE(count);
        createInfo.numLevels = count;
        ktxTexture1* texture1 = nullptr;
        auto result = ktxTexture1_Create(&createInfo,
                                        KTX_TEXTURE_CREATE_NO_STORAGE, &texture1);
        ktxTexture_unique_ptr texture1_raii{ktxTexture(texture1), ktxTexture_Deleter};
        EXPECT_EQ(result, KTX_INVALID_OPERATION);

        ktxTexture2* texture2 = nullptr;
        result = ktxTexture2_Create(&createInfo,
                                   KTX_TEXTURE_CREATE_NO_STORAGE, &texture2);
        ktxTexture_unique_ptr texture2_raii{ktxTexture(texture2), ktxTexture_Deleter};
        EXPECT_EQ(result, KTX_INVALID_OPERATION);
    }
}

/////////////////////////////////////////
// ktxTexture1/2 ktxTexture_GetRowPitch vs. ktxTexture_GetImageSize
////////////////////////////////////////

TEST(ktxTexture_GetRowPitch, GetRowPitchVsGetImageSize) {
    const uint32_t level = 0;
    KTX_error_code result;

    {  // KTXv1 texture (padding to KTX_GL_UNPACK_ALIGNMENT required)
        ktxTexture_unique_ptr texture1_raii{nullptr, ktxTexture_Deleter};
        ktxTexture1* texture1 = nullptr;
        ktxTextureCreateInfo createInfo;
        createInfo.glInternalformat = GL_SRGB8;
        createInfo.vkFormat = 0;
        createInfo.pDfd = nullptr;
        createInfo.baseWidth = 3;
        createInfo.baseHeight = 3;
        createInfo.baseDepth = 1;
        createInfo.numDimensions = 2;
        createInfo.numLevels = 1;
        createInfo.numLayers = 1;
        createInfo.numFaces = 1;
        createInfo.isArray = KTX_FALSE;
        createInfo.generateMipmaps = KTX_FALSE;
        result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE, &texture1);
        texture1_raii.reset(ktxTexture(texture1));
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture1 != NULL) << "ktxTexture1_Create failed: " << ktxErrorString(result);
        // 3 * 3 == 9 => should pad to 12 for KTXv1
        EXPECT_EQ(ktxTexture_GetRowPitch(ktxTexture(texture1), level) % KTX_GL_UNPACK_ALIGNMENT, 0u);
        // ktxTexture_GetRowPitch and ktxTexture_calcImageSize should both be consistent
        const size_t image_size_0 = ktxTexture_GetRowPitch(ktxTexture(texture1), level) *
                                    std::max(texture1->baseHeight >> level, 1u);
        const size_t image_size_1 =
            ktxTexture_calcImageSize(ktxTexture(texture1), level, KTX_FORMAT_VERSION_ONE);
        EXPECT_EQ(image_size_0, image_size_1);
    }

    {  // KTXv2 texture (no padding required)
        ktxTexture_unique_ptr texture2_raii{nullptr, ktxTexture_Deleter};
        ktxTexture2* texture2 = nullptr;
        ktxTextureCreateInfo createInfo;
        createInfo.glInternalformat = 0;
        createInfo.vkFormat = VK_FORMAT_R8G8B8_SRGB;
        createInfo.pDfd = nullptr;
        createInfo.baseWidth = 3;  // 3 * 3 == 9 => no padding for KTXv2
        createInfo.baseHeight = 3;
        createInfo.baseDepth = 1;
        createInfo.numDimensions = 2;
        createInfo.numLevels = 1;
        createInfo.numLayers = 1;
        createInfo.numFaces = 1;
        createInfo.isArray = KTX_FALSE;
        createInfo.generateMipmaps = KTX_FALSE;
        result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE, &texture2);
        texture2_raii.reset(ktxTexture(texture2));
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture2 != NULL) << "ktxTexture2_Create failed: " << ktxErrorString(result);
        // ktxTexture_GetRowPitch and ktxTexture_calcImageSize should both be consistent
        const size_t image_size_0 = ktxTexture_GetRowPitch(ktxTexture(texture2), level) *
                                    std::max(texture2->baseHeight >> level, 1u);
        const size_t image_size_1 =
            ktxTexture_calcImageSize(ktxTexture(texture2), level, KTX_FORMAT_VERSION_TWO);
        EXPECT_EQ(image_size_0, image_size_1);
    }
}

/////////////////////////////////////////////
// ktxTexture2_CreateCopyTest
////////////////////////////////////////////

TEST_F(ktxTexture2_CreateCopyTest, CreateCopy) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr copyTexture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             (ktxTexture**)&texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ktxTexture2* copyTexture = nullptr;
        result = ktxTexture2_CreateCopy(texture, &copyTexture);
        copyTexture_raii.reset((ktxTexture*)copyTexture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(copyTexture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);

        EXPECT_EQ(compareTexture(copyTexture), true);
        EXPECT_EQ(memcmp(texture->pData, copyTexture->pData, texture->dataSize),
                  0);
        EXPECT_EQ(memcmp(texture->_protected, copyTexture->_protected,
                         sizeof(ktxTexture_protected)), 0);
        ktx_size_t privateSize = sizeof(ktxTexture2_private)
                               + sizeof(ktxLevelIndexEntry)
                               * (texture->numLevels - 1);
        EXPECT_EQ(memcmp(texture->_private, copyTexture->_private,
                         privateSize), 0);
    }
}

TEST_P(ktxTexture2_CreateCopySupercompressedTest, CopiesDeferredImageData) {
    ASSERT_NE(ktxMemFile, nullptr);
    ktxTexture2* encoded = nullptr;
    auto result = ktxTexture2_CreateFromMemory(
        ktxMemFile.get(), ktxMemFileLen, KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
        &encoded);
    ktxTexture_unique_ptr encoded_raii{ktxTexture(encoded), ktxTexture_Deleter};
    ASSERT_EQ(result, KTX_SUCCESS);
    const ktx_size_t expectedSize = encoded->dataSize;
    const std::vector<ktx_uint8_t> expectedData(encoded->pData,
                                               encoded->pData + expectedSize);
    const std::vector<ktx_uint32_t> expectedDfd(
        encoded->pDfd, encoded->pDfd + *encoded->pDfd / sizeof(ktx_uint32_t));
    std::vector<ktx_size_t> expectedOffsets(encoded->numLevels);
    for (ktx_uint32_t level = 0; level < encoded->numLevels; level++) {
        ASSERT_EQ(ktxTexture2_GetImageOffset(encoded, level, 0, 0,
                                             &expectedOffsets[level]),
                  KTX_SUCCESS);
    }
    result = GetParam() == KTX_SS_ZSTD ? ktxTexture2_DeflateZstd(encoded, 3)
                                      : ktxTexture2_DeflateZLIB(encoded, 6);
    ASSERT_EQ(result, KTX_SUCCESS);
    // Ensure that allocating the compressed size cannot hold the copy.
    ASSERT_LT(encoded->dataSize, expectedSize);

    ktx_uint8_t* file = nullptr;
    ktx_size_t fileSize = 0;
    result = ktxTexture2_WriteToMemory(encoded, &file, &fileSize);
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> file_raii{file, std::free};
    ASSERT_EQ(result, KTX_SUCCESS);

    ktxTexture2* source = nullptr;
    result = ktxTexture2_CreateFromMemory(file, fileSize, 0, &source);
    ktxTexture_unique_ptr source_raii{ktxTexture(source), ktxTexture_Deleter};
    ASSERT_EQ(result, KTX_SUCCESS);
    ASSERT_EQ(source->pData, nullptr);
    ASSERT_EQ(source->supercompressionScheme, GetParam());

    ktxTexture2* copy = nullptr;
    result = ktxTexture2_CreateCopy(source, &copy);
    ktxTexture_unique_ptr copy_raii{ktxTexture(copy), ktxTexture_Deleter};
    ASSERT_EQ(result, KTX_SUCCESS);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(source->supercompressionScheme, KTX_SS_NONE);
    EXPECT_EQ(copy->supercompressionScheme, KTX_SS_NONE);
    EXPECT_EQ(copy->vkFormat, source->vkFormat);
    EXPECT_EQ(source->dataSize, expectedSize);
    ASSERT_EQ(copy->dataSize, expectedSize);
    ASSERT_NE(copy->pData, nullptr);
    EXPECT_NE(copy->pData, source->pData);
    ASSERT_EQ(*copy->pDfd, expectedDfd.front());
    EXPECT_EQ(memcmp(copy->pDfd, expectedDfd.data(), *copy->pDfd), 0);
    ASSERT_EQ(copy->numLevels, expectedOffsets.size());
    for (ktx_uint32_t level = 0; level < copy->numLevels; level++) {
        ktx_size_t offset = 0;
        ASSERT_EQ(ktxTexture2_GetImageOffset(copy, level, 0, 0, &offset),
                  KTX_SUCCESS);
        EXPECT_EQ(offset, expectedOffsets[level]);
    }
    source_raii.reset();
    EXPECT_EQ(memcmp(copy->pData, expectedData.data(), expectedSize), 0);
}

TEST_P(ktxTexture2_CreateCopySupercompressedTest, FailsWhenImageDataCannotBeInflated) {
    ASSERT_NE(ktxMemFile, nullptr);
    ktxTexture2* encoded = nullptr;
    auto result = ktxTexture2_CreateFromMemory(
        ktxMemFile.get(), ktxMemFileLen, KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
        &encoded);
    ktxTexture_unique_ptr encoded_raii{ktxTexture(encoded), ktxTexture_Deleter};
    ASSERT_EQ(result, KTX_SUCCESS);
    result = GetParam() == KTX_SS_ZSTD ? ktxTexture2_DeflateZstd(encoded, 3)
                                      : ktxTexture2_DeflateZLIB(encoded, 6);
    ASSERT_EQ(result, KTX_SUCCESS);

    ktx_uint8_t* file = nullptr;
    ktx_size_t fileSize = 0;
    result = ktxTexture2_WriteToMemory(encoded, &file, &fileSize);
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> file_raii{file, std::free};
    ASSERT_EQ(result, KTX_SUCCESS);
    // Zero the start of level 0's data, the Zstd frame's magic number or the
    // zlib header, so that the level cannot be inflated.
    ktxLevelIndexEntry level0;
    memcpy(&level0, file + KTX2_HEADER_SIZE, sizeof(level0));
    ASSERT_GE(level0.byteLength, 4U);
    ASSERT_LE(level0.byteOffset + level0.byteLength, fileSize);
    memset(file + level0.byteOffset, 0, 4);

    ktxTexture2* source = nullptr;
    result = ktxTexture2_CreateFromMemory(file, fileSize, 0, &source);
    ktxTexture_unique_ptr source_raii{ktxTexture(source), ktxTexture_Deleter};
    ASSERT_EQ(result, KTX_SUCCESS);
    ASSERT_EQ(source->pData, nullptr);

    // The copy must fail with the error of the load instead of copying the
    // image data that the failed load did not leave. Then again, after the
    // first load has failed.
    for (int i = 0; i < 2; i++) {
        ktxTexture2* copy = nullptr;
        result = ktxTexture2_CreateCopy(source, &copy);
        ktxTexture_unique_ptr copy_raii{ktxTexture(copy), ktxTexture_Deleter};
        EXPECT_EQ(result, KTX_FILE_DATA_ERROR);
        EXPECT_EQ(copy, nullptr);
        EXPECT_EQ(source->pData, nullptr);
        EXPECT_EQ(source->supercompressionScheme, GetParam());
    }
}

INSTANTIATE_TEST_SUITE_P(
    Supercompression, ktxTexture2_CreateCopySupercompressedTest,
    ::testing::Values(KTX_SS_ZSTD, KTX_SS_ZLIB),
    [](const ::testing::TestParamInfo<ktxSupercmpScheme>& info) {
        return info.param == KTX_SS_ZSTD ? "Zstd" : "Zlib";
    });

TEST_F(ktxTexture2_CreateCopyTest, FailsWhenImageDataCannotBeLoaded) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr copyTexture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        // Without its last byte the source does not have all the image data.
        ktxTexture2* texture = nullptr;
        result = createFromSourceOfUnknownSize(ktxMemFile.get(),
                                               ktxMemFileLen - 1,
                                               (ktxTexture**)&texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromStream failed: "
                                     << ktxErrorString(result);
        // The copy must not be made: it would share the texture's stream,
        // which destroying both would destruct twice. Then again, after the
        // first load has failed.
        for (int i = 0; i < 2; i++) {
            ktxTexture2* copyTexture = nullptr;
            result = ktxTexture2_CreateCopy(texture, &copyTexture);
            copyTexture_raii.reset((ktxTexture*)copyTexture);
            EXPECT_EQ(result, KTX_FILE_UNEXPECTED_EOF);
            EXPECT_TRUE(copyTexture == NULL);
            EXPECT_TRUE(texture->pData == NULL);
        }
    }
}

TEST_F(ktxTexture2_CreateCopyTest, CopiesTextureWithImageDataInCallerBuffer) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr copyTexture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                             0,
                                             (ktxTexture**)&texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        auto buf = std::make_unique<ktx_uint8_t[]>(texture->dataSize);
        EXPECT_EQ(ktxTexture2_LoadImageData(texture, buf.get(), texture->dataSize),
                  KTX_SUCCESS);
        ASSERT_TRUE(texture->pData == NULL);

        ktxTexture2* copyTexture = nullptr;
        result = ktxTexture2_CreateCopy(texture, &copyTexture);
        copyTexture_raii.reset((ktxTexture*)copyTexture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(copyTexture != NULL) << "ktxTexture2_CreateCopy failed: "
                                         << ktxErrorString(result);
        EXPECT_EQ(compareTexture(copyTexture), true);
        EXPECT_EQ(copyTexture->dataSize, texture->dataSize);
        EXPECT_TRUE(copyTexture->pData == NULL);
    }
}

TEST_F(ktxTexture2_CreateCopyTest, CopiesTextureCreatedWithNoStorage) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr copyTexture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    ktxTexture2* texture = nullptr;
    result = ktxTexture2_Create(&texinfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &texture);
    texture_raii.reset((ktxTexture*)texture);
    ASSERT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture->pData == NULL);

    ktxTexture2* copyTexture = nullptr;
    result = ktxTexture2_CreateCopy(texture, &copyTexture);
    copyTexture_raii.reset((ktxTexture*)copyTexture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(copyTexture != NULL) << "ktxTexture2_CreateCopy failed: "
                                     << ktxErrorString(result);
    EXPECT_EQ(compareTexture(copyTexture), true);
    EXPECT_TRUE(copyTexture->pData == NULL);
}

/////////////////////////////////////////////
// TestCreateInfo for size and offset tests.
////////////////////////////////////////////

class TestCreateInfo : public ktxTextureCreateInfo {
  public:
    TestCreateInfo() : TestCreateInfo(16) { }

    TestCreateInfo(ktx_uint32_t pixelSize)
    : TestCreateInfo(pixelSize, pixelSize, 1) { }

    TestCreateInfo(ktx_uint32_t width, ktx_uint32_t height, ktx_uint32_t depth)
    : TestCreateInfo(width, height, depth, 2, GL_RGBA8,
                     VK_FORMAT_R8G8B8A8_UNORM, KTX_FALSE, 1, 1) { }

    TestCreateInfo(ktx_uint32_t width, ktx_uint32_t height, ktx_uint32_t depth,
                   ktx_uint32_t dimensions, ktx_uint32_t internalformat,
                   ktx_uint32_t vkformat, ktx_bool_t array, ktx_uint32_t faces,
                   ktx_uint32_t layers) {
        baseWidth = width;
        baseHeight = height;
        baseDepth = depth;
        numDimensions = dimensions;
        generateMipmaps = KTX_FALSE;
        glInternalformat = internalformat;
        vkFormat = vkformat;
        isArray = array;
        numFaces = faces;
        numLayers = layers;
        numLevels = levelsFromSize(width, height, depth);
    };

    static ktx_uint32_t
    levelsFromSize(ktx_uint32_t width, ktx_uint32_t height, ktx_uint32_t depth) {
        ktx_uint32_t mipLevels;
        ktx_uint32_t max_dim = MAX(MAX(width, height), depth);
        for (mipLevels = 1; max_dim != 1; mipLevels++, max_dim >>= 1) { }
        return mipLevels;
    }
};

/////////////////////////////////////////
// ktxTexture_calcImageSize tests
////////////////////////////////////////

TEST(ktxTexture_calcImageSize, ImageSizeAtEachLevelRGBA2D) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    // Sizes for 16x16, 5 level RGBA8 texture.
    // level 0 ... level 4
    ktx_uint32_t ktx1sizes[] = {1024, 256, 64, 16, 4};
    ktx_uint32_t ktx2sizes[] = {1024, 256, 64, 16, 4};


    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE, (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t imageSize;
        imageSize = ktxTexture_calcImageSize(texture, i,
                                             KTX_FORMAT_VERSION_ONE);
        EXPECT_EQ(imageSize, ktx1sizes[i]);
        imageSize = ktxTexture_calcImageSize(texture, i,
                                             KTX_FORMAT_VERSION_TWO);
        EXPECT_EQ(imageSize, ktx2sizes[i]);
    }
}

TEST(ktxTexture_calcImageSize, ImageSizeAtEachLevelRGB2D) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo(9, 9, 1, 2, GL_RGB8,
                              VK_FORMAT_R8G8B8_UNORM, KTX_FALSE, 1, 1);
    KTX_error_code result;
    // Sizes for 9x9, 4 level RGB8 texture.
    // level 0 ... level 4
    ktx_uint32_t ktx1sizes[] = {28*9, 12*4, 8*2, 4*1};
    ktx_uint32_t ktx2sizes[] = {27*9, 12*4, 6*2, 3*1};

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t imageSize;
        imageSize = ktxTexture_calcImageSize(texture, i,
                                             KTX_FORMAT_VERSION_ONE);
        EXPECT_EQ(imageSize, ktx1sizes[i]);
        imageSize = ktxTexture_calcImageSize(texture, i,
                                             KTX_FORMAT_VERSION_TWO);
        EXPECT_EQ(imageSize, ktx2sizes[i]);
    }
}

/////////////////////////////////////////
// ktxTexture_calcLevelSize tests
////////////////////////////////////////

TEST(ktxTexture_calcLevelSize, SizeOfEachLevelRGBA2D) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    // Sizes for 16x16, 5 level RGBA8 texture.
    // level 0 ... level 4
    ktx_uint32_t ktx1sizes[] = {1024, 256, 64, 16, 4};
    ktx_uint32_t ktx2sizes[] = {1024, 256, 64, 16, 4};

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelSize;
        levelSize = ktxTexture_calcLevelSize(texture, i,
                                             KTX_FORMAT_VERSION_ONE);
        EXPECT_EQ(levelSize, ktx1sizes[i]);
        levelSize = ktxTexture_calcLevelSize(texture, i,
                                             KTX_FORMAT_VERSION_TWO);
        EXPECT_EQ(levelSize, ktx2sizes[i]);
    }
}

TEST(ktxTexture_calcLevelSize, SizeOfEachLevelRGB2D) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo(9, 9, 1, 2, GL_RGB8,
                              VK_FORMAT_R8G8B8_UNORM, KTX_FALSE, 1, 1);
    KTX_error_code result;
    // Sizes for 9x9, 4 level RGB8 texture.
    // level 0 ... level 4
    ktx_uint32_t ktx1sizes[] = {28*9, 12*4, 8*2, 4*1};
    ktx_uint32_t ktx2sizes[] = {27*9, 12*4, 6*2, 3*1};

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset((ktxTexture*)texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelSize;
        levelSize = ktxTexture_calcLevelSize(texture, i,
                                             KTX_FORMAT_VERSION_ONE);
        EXPECT_EQ(levelSize, ktx1sizes[i]);
        levelSize = ktxTexture_calcLevelSize(texture, i,
                                             KTX_FORMAT_VERSION_TWO);
        EXPECT_EQ(levelSize, ktx2sizes[i]);
    }
}

/////////////////////////////////////////
// ktxTexture_calcLevelOffset tests
////////////////////////////////////////

TEST(ktxTexture_calcLevelOffset, OffsetOfEachLevelRGBA2D) {
    ktxTexture_unique_ptr ktx1texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr ktx2texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    // Offsets for 16x16, 5 level RGBA8 texture.
    // KTX 1: level 0 ... level 4
    ktx_uint32_t ktx1offsets[] = {0, 1024, 1024+256, 1024+256+64, 1024+256+64+16};
    // KTX 2: level 0 ... level 4 with mip padding to a 4 byte alignment.
    ktx_uint32_t ktx2offsets[] = {4+16+64+256, 4+16+64, 4+16, 4, 0};

    ktxTexture1* ktx1texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx1texture);
    ktx1texture_raii.reset((ktxTexture*)ktx1texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx1texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);

    ktxTexture2* ktx2texture = nullptr;
    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx2texture);
    ktx2texture_raii.reset((ktxTexture*)ktx2texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx2texture != NULL) << "ktxTexture2_Create failed: "
                                 << ktxErrorString(result);
    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelOffset;
        levelOffset = ktxTexture1_calcLevelOffset(ktx1texture, i);
        EXPECT_EQ(levelOffset, ktx1offsets[i]);
        levelOffset = ktxTexture2_calcLevelOffset(ktx2texture, i);
        EXPECT_EQ(levelOffset, ktx2offsets[i]);
    }
}

TEST(ktxTexture_calcLevelOffset, OffsetOfEachLevelRGB2D) {
    ktxTexture_unique_ptr ktx1texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture_unique_ptr ktx2texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo(9, 9, 1, 2, GL_RGB8,
                              VK_FORMAT_R8G8B8_UNORM, KTX_FALSE, 1, 1);
    KTX_error_code result;
    // Offsets for 9x9, 4 level RGB8 texture.
    // KTX 1: level 0 ... level 4
    ktx_uint32_t ktx1offsets[] = {0, 28*9, 28*9+12*4, 28*9+12*4+8*2};
    // KTX 2: level 0 ... level 4 with mip padding to a 12 byte alignment.
    ktx_uint32_t ktx2offsets[] = {12*4+24, 6*2+12, 3*1+9, 0};

    ktxTexture1* ktx1texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx1texture);
    ktx1texture_raii.reset((ktxTexture*)ktx1texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx1texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    ktxTexture2* ktx2texture = nullptr;
    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx2texture);
    ktx2texture_raii.reset((ktxTexture*)ktx2texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx2texture != NULL) << "ktxTexture2_Create failed: "
                                 << ktxErrorString(result);

    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelOffset;
        levelOffset = ktxTexture1_calcLevelOffset(ktx1texture, i);
        EXPECT_EQ(levelOffset, ktx1offsets[i]);
        levelOffset = ktxTexture2_calcLevelOffset(ktx2texture, i);
        EXPECT_EQ(levelOffset, ktx2offsets[i]);
    }
}

TEST(ktxTexture_calcLevelOffset, OffsetOfEachLevelD16_UNORM_S8_UINT) {
    ktxTexture_unique_ptr ktx2texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo(9, 9, 1, 2, 0,
                              VK_FORMAT_D16_UNORM_S8_UINT, KTX_FALSE, 1, 1);
    KTX_error_code result;
    // Offsets for 9x9, 4 level  texture.
    // KTX 2: level 0 ... level 4 with mip padding to a 4 byte alignment.
    ktx_uint32_t ktx2offsets[] = {4+16+64, 4+16, 4, 0};

    ktxTexture2* ktx2texture = nullptr;
    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx2texture);
    ktx2texture_raii.reset((ktxTexture*)ktx2texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx2texture != NULL) << "ktxTexture2_Create failed: "
                                 << ktxErrorString(result);

    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelOffset;
        levelOffset = ktxTexture2_calcLevelOffset(ktx2texture, i);
        EXPECT_EQ(levelOffset, ktx2offsets[i]);
    }
}

TEST(ktxTexture_calcLevelOffset, OffsetOfEachLevelD32_SFLOAT_S8_UINT) {
    ktxTexture_unique_ptr ktx2texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo(9, 9, 1, 2, 0,
                              VK_FORMAT_D32_SFLOAT_S8_UINT, KTX_FALSE, 1, 1);
    KTX_error_code result;
    // Offsets for 9x9, 4 level  texture.
    // KTX 2: level 0 ... level 4 with mip padding to an 8 byte alignment.
    ktx_uint32_t ktx2offsets[] = {8+32+128, 8+32, 8, 0};

    ktxTexture2* ktx2texture = nullptr;
    result = ktxTexture2_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                &ktx2texture);
    ktx2texture_raii.reset((ktxTexture*)ktx2texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(ktx2texture != NULL) << "ktxTexture2_Create failed: "
                                 << ktxErrorString(result);

    for (ktx_uint32_t i = 0; i < createInfo.numLevels; i++) {
        ktx_size_t levelOffset;
        levelOffset = ktxTexture2_calcLevelOffset(ktx2texture, i);
        EXPECT_EQ(levelOffset, ktx2offsets[i]);
    }
}

/////////////////////////////////////////
// ktxTexture_GetImageOffset tests
////////////////////////////////////////

TEST(ktxTexture_GetImageOffsetTest, InvalidOpOnLevelFaceLayerTooBig) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    ktx_size_t offset;

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, createInfo.numLevels, 0, 0, &offset),
              KTX_INVALID_OPERATION);
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 0, createInfo.numLayers, 0, &offset),
              KTX_INVALID_OPERATION);
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 0, 0, createInfo.numFaces, &offset),
              KTX_INVALID_OPERATION);
}

TEST(ktxTexture_GetImageOffsetTest, ImageOffsetLevel) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    //using createFlagBits = typename WriterTestHelper<GLubyte, 4, GL_RGBA8>::createFlagBits;
    TextureWriterTestHelper<GLubyte, 4, GL_RGBA8> helper;

    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 16, 16, 1);
    KTX_error_code result;
    ktx_size_t expectedOffset, imageSize, offset;

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&helper.createInfo,
                               KTX_TEXTURE_CREATE_NO_STORAGE,
                               (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 0, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, 0U);
    // GL_RGBA8 is 1 x 4 bytes.
    imageSize = helper.createInfo.baseWidth
                * helper.createInfo.baseHeight * 1 * 4;
    expectedOffset = imageSize;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
    // The image used to calculate imageDataSize has the same dimensions and
    // internalformat as those specified by createInfo.
    expectedOffset = helper.imageDataSize - 4;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, helper.createInfo.numLevels - 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
}

TEST(ktxTexture_GetImageOffsetTest, ImageOffsetWithRowPadding) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    ktx_size_t expectedOffset, imageSize, offset;
    ktx_uint32_t rowBytes, rowRounding;

    // Pick type and size that requires row padding for KTX_GL_UNPACK_ALIGNMENT.
    createInfo.glInternalformat = GL_RGB8;
    createInfo.baseWidth = 9;
    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    rowBytes = 9 * 3;
    rowRounding = ROUNDING(rowBytes);
    imageSize = (rowBytes + rowRounding) * texture->baseHeight;
    expectedOffset = imageSize;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);

    expectedOffset = 0;
    for (ktx_uint32_t i = 0; i < texture->numLevels - 1; i++) {
        ktx_uint32_t levelWidth = MAX(1, texture->baseWidth >> i);
        ktx_uint32_t levelHeight = MAX(1, texture->baseHeight >> i);

        int levelRowBytes = levelWidth * 3;
        rowRounding = ROUNDING(levelRowBytes);
        levelRowBytes += rowRounding;
        imageSize = levelRowBytes * levelHeight;
        expectedOffset += imageSize;
    }
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, createInfo.numLevels - 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
}

TEST(ktxTexture_GetImageOffsetTest, ImageOffsetArray) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    ktx_size_t expectedOffset, offset;
    ktx_uint32_t rowBytes, rowRounding, imageSize, layerSize;
    ktx_uint32_t levelWidth, levelHeight, levelImageSize, levelRowBytes;

    createInfo.glInternalformat = GL_RGB8;
    createInfo.baseWidth = 9;
    createInfo.numLayers = 3;
    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    rowBytes = 9 * 3;
    rowRounding = ROUNDING(rowBytes);
    imageSize = (rowBytes + rowRounding) * createInfo.baseHeight;
    layerSize = imageSize * texture->numFaces;
    expectedOffset = layerSize * texture->numLayers;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
    levelWidth = MAX(1, texture->baseWidth >> 1);
    levelHeight = MAX(1, texture->baseHeight >> 1);
    levelRowBytes = levelWidth * 3;
    rowRounding = ROUNDING(levelRowBytes);
    levelRowBytes += rowRounding;
    levelImageSize = levelRowBytes * levelHeight;
    expectedOffset += levelImageSize * 2;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 2, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
}

TEST(ktxTexture_GetImageOffsetTest, ImageOffsetFace) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    ktx_size_t expectedOffset, offset;
    ktx_uint32_t rowBytes, rowRounding, imageSize, layerSize;
    ktx_uint32_t levelWidth, levelHeight, levelImageSize, levelRowBytes;

    createInfo.glInternalformat = GL_RGB8;
    createInfo.baseWidth = 9;
    createInfo.baseHeight = 9;
    createInfo.numLevels = 4;
    createInfo.numLayers = 1;
    createInfo.numFaces = 6;

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    rowBytes = 9 * 3;
    rowRounding = ROUNDING(rowBytes);
    imageSize = (rowBytes + rowRounding) * texture->baseHeight;
    layerSize = imageSize * texture->numFaces;
    expectedOffset = imageSize * 4;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 0, 0, 4, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
    levelWidth = MAX(1, texture->baseWidth >> 1);
    levelHeight = MAX(1, texture->baseHeight >> 1);
    levelRowBytes = levelWidth * 3;
    rowRounding = ROUNDING(levelRowBytes);
    levelRowBytes += rowRounding;
    levelImageSize = levelRowBytes * levelHeight;
    expectedOffset = layerSize + levelImageSize * 3;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 0, 3, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
}

TEST(ktxTexture_GetImageOffsetTest, ImageOffsetArrayFace) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    TestCreateInfo createInfo;
    KTX_error_code result;
    ktx_size_t expectedOffset, offset;
    ktx_uint32_t rowBytes, rowRounding, imageSize, layerSize;
    ktx_uint32_t levelWidth, levelHeight, levelImageSize, levelRowBytes;

    createInfo.glInternalformat = GL_RGB8;
    createInfo.baseWidth = 9;
    createInfo.baseWidth = 9;
    createInfo.baseHeight = 9;
    createInfo.numLevels = 4;
    createInfo.numLayers = 3;
    createInfo.numFaces = 6;

    ktxTexture* texture = nullptr;
    result = ktxTexture1_Create(&createInfo, KTX_TEXTURE_CREATE_NO_STORAGE,
                                (ktxTexture1**)&texture);
    texture_raii.reset(texture);
    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                 << ktxErrorString(result);
    rowBytes = 9 * 3;
    rowRounding = ROUNDING(rowBytes);
    imageSize = (rowBytes + rowRounding) * createInfo.baseHeight;
    layerSize = imageSize * texture->numFaces;
    expectedOffset = layerSize * createInfo.numLayers;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 0, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
    levelWidth = MAX(1, createInfo.baseWidth >> 1);
    levelHeight = MAX(1, createInfo.baseHeight >> 1);
    levelRowBytes = levelWidth * 3;
    rowRounding = ROUNDING(levelRowBytes);
    levelRowBytes += rowRounding;
    levelImageSize = levelRowBytes * levelHeight;
    expectedOffset += levelImageSize * texture->numFaces * 2;
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 2, 0, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
    expectedOffset += levelImageSize * 3; // 3 faces
    EXPECT_EQ(ktxTexture_GetImageOffset(texture, 1, 2, 3, &offset),
              KTX_SUCCESS);
    EXPECT_EQ(offset, expectedOffset);
}

/////////////////////////////////////////
// ktxTexture_Write tests
////////////////////////////////////////

TEST_F(ktxTexture1WriteTestRGB8, Write1D) {
    helper.resize(createFlagBits::eNone, 1, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteTestRGB8, Write1DNeedsPadding) {
    helper.resize(createFlagBits::eNone, 1, 1, 1, 9, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteTestRGBA8, Write1DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteTestRGB8, Write1DArray) {
    helper.resize(createFlagBits::eArray, 4, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteTestRGBA8, Write1DArrayMipmap) {
    helper.resize(createFlagBits::eMipmapped | createFlagBits::eArray,
                  4, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteTestRGB8, Write2D) {
    helper.resize(createFlagBits::eNone, 1, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGB8, Write2DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGBA8, Write2DArray) {
    helper.resize(createFlagBits::eArray, 4, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGBA8, Write2DArrayMipmap) {
    helper.resize(createFlagBits::eArray | createFlagBits::eMipmapped,
                  4, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGB8, 3D) {
    helper.resize(createFlagBits::eNone,1, 1, 3, 32, 32, 32);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGB8, Write3DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 3, 8, 8, 2);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGB8, WriteCubemap) {
    helper.resize(createFlagBits::eNone, 1, 6, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRGBA8, WriteCubemapMipmap) {
    helper.resize(createFlagBits::eMipmapped,
                  1, 6, 2, 32, 32, 1);
    runTest(true);
}
TEST_F(ktxTexture1WriteTestRGBA8, WriteCubemapArrayMipmap) {
    helper.resize(createFlagBits::eMipmapped | createFlagBits::eArray,
                  4, 6, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteTestRG16, Write2DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest(true);
}

//----------------------------------------------------------
// Template for base fixture for ktxTexture_WriteKTX2 tests.
//----------------------------------------------------------

#include "vkformat_enum.h"
#define LIBKTX // To make dfd.h not include vulkan/vulkan_core.h.
#include "dfdutils/dfd.h"

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTexture1WriteKTX2TestBase
      : public ktxTexture1WriteTestBase<component_type, numComponents, internalformat> {
  public:
    using createFlags = typename WriterTestHelper<component_type, numComponents, internalformat>::createFlags;
    using ktxTexture1WriteTestBase<component_type, numComponents, internalformat>::helper;

    ktxTexture1WriteKTX2TestBase() {
        requiredLevelAlignment = lcm4(sizeof(component_type) * numComponents);
    }

    void runTest(bool writeOrientationMeta, bool writeWriterMeta = true) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        ktxHashList_unique_ptr hl_raii{nullptr, ktxHashList_Destroy};

        KTX_error_code result;
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile{nullptr, std::free};
        ktx_size_t ktxMemFileLen;
        ktx_uint8_t* filePtr;

        ktxHashList* hl;
        ktxHashList_Create(&hl);
        hl_raii.reset(hl);

        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> kvData{nullptr, std::free};
        ktx_uint32_t kvDataLen;

        ktxTexture1* texture = nullptr;
        result = ktxTexture1_Create(&helper.createInfo,
                                   KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                   &texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                     << ktxErrorString(result);

        if (writeOrientationMeta) {
            // Reminder: this is for the KTX 1 texture we have just created.
            ktxHashList_AddKVPair(&texture->kvDataHead, KTX_ORIENTATION_KEY,
                                  (unsigned int)strlen(helper.orientation) + 1,
                                  helper.orientation);
            // This is for the comparison metadata.
            ktxHashList_AddKVPair(hl, KTX_ORIENTATION_KEY,
                                  (unsigned int)strlen(helper.orientation_ktx2) + 1,
                                  helper.orientation_ktx2);
        }
        // N.B. Writer metadata is not legal in a KTX v1 file but we know
        // we're going to write this out as a v2 file so okay.
        if (writeWriterMeta) {
            ktxHashList_AddKVPair(&texture->kvDataHead, KTX_WRITER_KEY,
                                  (uint32_t)helper.writer_ktx2.size(),
                                  helper.writer_ktx2.data());
            ktxHashList_AddKVPair(hl, KTX_WRITER_KEY,
                                  (uint32_t)helper.writer_ktx2.size(),
                                  helper.writer_ktx2.data());
        }
        // Now update the comparison metadata by doing the things WriteKTX2 is
        // supposed to do so we can check it's actually doing it..
        ktxHashListEntry* pWriter = nullptr;;
        ktxHashList_FindEntry(hl, KTX_WRITER_KEY, &pWriter);
        result = appendLibId(hl, pWriter);
        EXPECT_EQ(result, KTX_SUCCESS);
        ktxHashList_Sort(hl);
        // And retrieve the comparison metadata.
        ktx_uint8_t* pKvData;
        ktxHashList_Serialize(hl, &kvDataLen, &pKvData);
        kvData.reset(pKvData);

        result = helper.copyImagesToTexture(texture);
        EXPECT_EQ(result, KTX_SUCCESS);

        EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);

        ktx_uint8_t* pKtxMemFile;
        result = ktxTexture1_WriteKTX2ToMemory(texture,
                                               &pKtxMemFile,
                                               &ktxMemFileLen);
        ktxMemFile.reset(pKtxMemFile);

        ASSERT_TRUE(result == KTX_SUCCESS) << "ktxTexture_WriteKTX2ToMemory failed: "
                                           << ktxErrorString(result);

        KTX_header2* header = (KTX_header2*)ktxMemFile.get();

        EXPECT_EQ(memcmp(header, ktxId2, sizeof(ktxId2)), 0);
        EXPECT_EQ(helper.texinfo.compare(header), true);

        // Check the format descriptor.
        // This uses the same code to generate the comparator DFD as the
        // code under test. However we have separate tests for the
        // generator, so can be reasonably confident in it. This test
        // ensures there is a DFD in the file.
        std::unique_ptr<ktx_uint32_t, decltype(std::free)*> dfd{vk2dfd(static_cast<VkFormat>(header->vkFormat)), std::free};
        EXPECT_EQ(memcmp(ktxMemFile.get() + header->dataFormatDescriptor.byteOffset,
                         dfd.get(),
                         *dfd), 0);

        // Check the metadata.
        filePtr = ktxMemFile.get() + header->keyValueData.byteOffset;
        EXPECT_EQ(header->keyValueData.byteLength, kvDataLen);
        EXPECT_EQ(memcmp(filePtr, kvData.get(), kvDataLen), 0);
        filePtr += kvDataLen;

#if 0
        if (writeOrientationMeta) {
            EXPECT_EQ(header->keyValueData.byteLength,
                      helper.kvDataLenAll_ktx2);
            EXPECT_EQ(memcmp(filePtr, helper.kvDataAll_ktx2.get(),
                             helper.kvDataLenAll_ktx2), 0);
            filePtr += helper.kvDataLenAll_ktx2;
        } else {
            EXPECT_EQ(header->keyValueData.byteLength,
                      helper.kvDataLenWriter_ktx2);
            EXPECT_EQ(memcmp(filePtr, helper.kvDataWriter_ktx2.get(),
                             helper.kvDataLenWriter_ktx2), 0);
            filePtr += helper.kvDataLenWriter_ktx2;
        }
#endif
        // Offset of level 0 is first item in leveIndex after header.
        ktxLevelIndexEntry* levelIndex =
            reinterpret_cast<ktxLevelIndexEntry*>(ktxMemFile.get() + sizeof(*header));

        ktx_uint64_t prevOffset = UINT64_MAX;
        for (ktx_uint32_t level = 0; level < helper.numLevels; level++) {
            ktx_uint64_t levelOffset = levelIndex[level].byteOffset;
            // Check offset is properly aligned.
            EXPECT_EQ(levelOffset % requiredLevelAlignment, 0U);
            // Check mipmaps are in order of increasing size in the file
            // therefore each offset should be smaller than the previous.
            EXPECT_LE(levelOffset, prevOffset);
            prevOffset = levelOffset;
        }

        EXPECT_EQ(helper.compareRawImages(levelIndex, ktxMemFile.get()), true);
    }

    // Test rejection of unrecognized keys and passing of proprietary keys.
    void runTest(const char* unrecognizedKey, const char* proprietaryKey) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        ktxHashList_unique_ptr hl_raii{nullptr, ktxHashList_Destroy};
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> kvData_raii{nullptr, std::free};
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktxMemFile_raii{nullptr, std::free};

        KTX_error_code result;
        ktx_size_t ktxMemFileLen;
        ktx_uint8_t* filePtr;
        ktx_uint32_t kvDataLen;

        ktxTexture1* texture = nullptr;
        result = ktxTexture1_Create(&helper.createInfo,
                                   KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                   &texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                     << ktxErrorString(result);

        ktxHashList* hl;
        ktxHashList_Create(&hl);
        hl_raii.reset(hl);

        ktxHashList* hlists[2] = {&texture->kvDataHead, hl};
        // Add desired keys & values to both the texture and a comparator.
        char rubbishValue[] = "some rubbish value";
        for (uint32_t i = 0; i < 2; i++) {
            // N.B. Writer metadata is not legal in a KTX v1 file but we know
            // we're going to write this out as a v2 file so okay.
            ktxHashList_AddKVPair(hlists[i], KTX_WRITER_KEY,
                                  (uint32_t)helper.writer_ktx2.size(),
                                  helper.writer_ktx2.data());
            if (unrecognizedKey) {
                ktxHashList_AddKVPair(hlists[i], unrecognizedKey,
                                      sizeof(rubbishValue),
                                      rubbishValue);
            }
            if (proprietaryKey) {
                ktxHashList_AddKVPair(hlists[i], proprietaryKey,
                                      sizeof(rubbishValue),
                                      rubbishValue);
            }
            ktxHashList_Sort(hlists[i]);
        }
        // Get the library to add its Id to the writer key so it will be
        // included in the serialized data.
        ktxHashListEntry* pWriter;
        ktxHashList_FindEntry(hl, KTX_WRITER_KEY, &pWriter);
        appendLibId(hl, pWriter);
        ktxHashList_Sort(hl);

        ktx_uint8_t* kvData;
        ktxHashList_Serialize(hl, &kvDataLen, &kvData);
        kvData_raii.reset(kvData);

        result = helper.copyImagesToTexture(texture);
        EXPECT_EQ(result, KTX_SUCCESS);

        EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);

        ktx_uint8_t* ktxMemFile;
        result = ktxTexture1_WriteKTX2ToMemory(texture,
                                               &ktxMemFile,
                                               &ktxMemFileLen);
        ktxMemFile_raii.reset(ktxMemFile);

        if (unrecognizedKey == NULL) {
            ASSERT_TRUE(result == KTX_SUCCESS) << "ktxTexture_WriteKTX2ToMemory failed: "
                                               << ktxErrorString(result);

            KTX_header2* header = (KTX_header2*)ktxMemFile;

            EXPECT_EQ(memcmp(header, ktxId2, sizeof(ktxId2)), 0);
            EXPECT_EQ(helper.texinfo.compare(header), true);

            // Check the format descriptor.
            std::unique_ptr<ktx_uint32_t, decltype(std::free)*> dfd{
                vk2dfd(static_cast<VkFormat>(header->vkFormat)), std::free};
            EXPECT_EQ(memcmp(ktxMemFile + header->dataFormatDescriptor.byteOffset,
                             dfd.get(),
                             *dfd), 0);

            // Check the metadata.
            filePtr = ktxMemFile + header->keyValueData.byteOffset;
            EXPECT_EQ(header->keyValueData.byteLength, kvDataLen);
            EXPECT_EQ(memcmp(filePtr, kvData, kvDataLen), 0);
            filePtr += helper.kvDataLen;

            // Offset of level 0 is first item in leveIndex after header.
            ktxLevelIndexEntry* levelIndex =
                reinterpret_cast<ktxLevelIndexEntry*>(ktxMemFile + sizeof(*header));

            ktx_uint64_t offset = UINT64_MAX;
            for (ktx_uint32_t level = 0; level < helper.numLevels; level++) {
                ktx_uint64_t levelOffset = levelIndex[level].byteOffset;
                // Check offset is properly aligned.
                EXPECT_EQ(levelOffset % requiredLevelAlignment, 0U);
                // Check mipmaps are in order of increasing size in the file
                // therefore each offset should be smaller than the previous.
                EXPECT_LE(levelOffset, offset);
                offset = levelOffset;
            }

            EXPECT_EQ(helper.compareRawImages(levelIndex, ktxMemFile), true);
        } else {
            EXPECT_EQ(result, KTX_INVALID_OPERATION);
        }
    }
  protected:
    ktx_uint32_t requiredLevelAlignment;
};

class ktxTexture1WriteKTX2TestRGBA8: public ktxTexture1WriteKTX2TestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture1WriteKTX2TestRGB8: public ktxTexture1WriteKTX2TestBase<GLubyte, 3, GL_RGB8> { };
class ktxTexture1WriteKTX2TestRG16: public ktxTexture1WriteKTX2TestBase<GLushort, 2, GL_RG16> { };

/////////////////////////////////////////
// ktxTexture_WriteKTX2 tests
////////////////////////////////////////

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write1DNoOrientationMetadata) {
    helper.resize(createFlagBits::eNone, 1, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write1DNoWriterMetadata) {
    helper.resize(createFlagBits::eNone, 1, 1, 1, 32, 1, 1);
    runTest(false, false);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write1DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 1, 32, 1, 1);
    runTest(false);
}


TEST_F(ktxTexture1WriteKTX2TestRGB8, Write1DArray) {
    helper.resize(createFlagBits::eArray, 4, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write1DArrayMipmap) {
    helper.resize(createFlagBits::eMipmapped | createFlagBits::eArray,
                  4, 1, 1, 32, 1, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write2DNoOrientationMetadata) {
    helper.resize(createFlagBits::eNone, 1, 1, 2, 32, 32, 1);
    runTest(false);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write2DNoWriterMetadata) {
    helper.resize(createFlagBits::eNone, 1, 1, 2, 32, 32, 1);
    runTest(false, false);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write2DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write2DMipmapUnrecognizedMetadata1) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest("KTXOrientation", NULL);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write2DMipmapUnrecognizedMetadata2) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest("ktxOrientation", NULL);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write2DMipmapProprietaryMetadata) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest(NULL, "MyProprietaryKey");
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write2DMipmapUnrecogAndPropMetadata) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest("KTXOrientation", "MyProprietaryKey");
}
TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write2DArray) {
    helper.resize(createFlagBits::eArray, 4, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, Write2DArrayMipmap) {
    helper.resize(createFlagBits::eArray | createFlagBits::eMipmapped,
                  4, 1, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, 3D) {
    helper.resize(createFlagBits::eNone,1, 1, 3, 32, 32, 32);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, Write3DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 3, 8, 8, 2);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGB8, WriteCubemap) {
    helper.resize(createFlagBits::eNone, 1, 6, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, WriteCubemapMipmap) {
    helper.resize(createFlagBits::eMipmapped,
                  1, 6, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRGBA8, WriteCubemapArrayMipmap) {
    helper.resize(createFlagBits::eMipmapped | createFlagBits::eArray,
                  4, 6, 2, 32, 32, 1);
    runTest(true);
}

TEST_F(ktxTexture1WriteKTX2TestRG16, Write2DMipmap) {
    helper.resize(createFlagBits::eMipmapped, 1, 1, 2, 32, 32, 1);
    runTest(true);
}

//----------------------------------------------------------
// Template for base fixture for ktxTexture2_Read tests.
//----------------------------------------------------------

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTexture2ReadTestBase
      : public ktxTexture1WriteTestBase<component_type, numComponents, internalformat> {
  public:
    using createFlags = typename WriterTestHelper<component_type, numComponents, internalformat>::createFlags;
    using ktxTexture1WriteTestBase<component_type, numComponents, internalformat>::helper;

    ktxTexture2ReadTestBase() { }

    void resize(createFlags flags,
                ktx_uint32_t numLayers, ktx_uint32_t numFaces,
                ktx_uint32_t numDimensions,
                ktx_uint32_t width, ktx_uint32_t height, ktx_uint32_t depth)
    {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;

        helper.resize(flags, numLayers, numFaces, numDimensions,
                      width, height, depth);

        ktxTexture1* texture = nullptr;
        result = ktxTexture1_Create(&helper.createInfo,
                                    KTX_TEXTURE_CREATE_ALLOC_STORAGE,
                                    &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture1_Create failed: "
                                     << ktxErrorString(result);

        // Reminder: this is for the KTX 1 texture we have just created.
        ktxHashList_AddKVPair(&texture->kvDataHead, KTX_ORIENTATION_KEY,
                              (unsigned int)strlen(helper.orientation) + 1,
                              helper.orientation);
        ktxHashList_AddKVPair(&texture->kvDataHead, KTX_WRITER_KEY,
                              (uint32_t)helper.writer_ktx2.size(),
                              helper.writer_ktx2.data());

        result = helper.copyImagesToTexture(texture);
        EXPECT_EQ(result, KTX_SUCCESS);

        EXPECT_EQ(helper.compareTexture1Images(texture->pData), true);

        ktx_uint8_t* pKtx2MemFile;
        result = ktxTexture1_WriteKTX2ToMemory(texture,
                                               &pKtx2MemFile,
                                               &ktx2MemFileLen);
        ktx2MemFile.reset(pKtx2MemFile);

        ASSERT_TRUE(result == KTX_SUCCESS) << "ktxTexture1_WriteKTX2ToMemory failed: "
                                           << ktxErrorString(result);
        fileHeader = (KTX_header2*)ktx2MemFile.get();
        levelIndex = (ktxLevelIndexEntry*)(ktx2MemFile.get() + sizeof(KTX_header2));
    }

    void runTest() {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;

        ktxTexture2* texture2 = nullptr;
        result = ktxTexture2_CreateFromMemory(ktx2MemFile.get(), ktx2MemFileLen,
                                        KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                        &texture2);
        texture_raii.reset((ktxTexture*)texture2);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture2 != NULL) << "ktxTexture2_Create failed: "
                                      << ktxErrorString(result);

        EXPECT_EQ(texture2->classId, ktxTexture2_c);
        EXPECT_EQ(helper.texinfo.compare(texture2), true);
        EXPECT_NE(texture2->kvDataHead, (ktxKVListEntry*)0);

        // Check the levelOffsets are as expected.
        ktx_size_t baseOffset = levelIndex[helper.numLevels - 1].byteOffset;
        for (ktx_uint32_t level = 0; level < texture2->numLevels; level++) {
            ktx_size_t levelOffset;
            result = ktxTexture2_GetImageOffset(texture2, level, 0, 0,
                                                &levelOffset);
            EXPECT_EQ(result, KTX_SUCCESS);
            EXPECT_EQ(levelOffset, levelIndex[level].byteOffset - baseOffset);
        }
    }

    protected:
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> ktx2MemFile{nullptr, std::free};
        ktx_size_t ktx2MemFileLen;
        KTX_header2* fileHeader;        /* non-owning ptr */
        ktxLevelIndexEntry* levelIndex; /* non-owning ptr */
};

class ktxTexture2ReadTestRGBA8: public ktxTexture2ReadTestBase<GLubyte, 4, GL_RGBA8> { };

/////////////////////////////////////////
// ktxTexture_WriteKTX2 tests
////////////////////////////////////////

TEST_F(ktxTexture2ReadTestRGBA8, Read1D) {
    resize(createFlagBits::eNone, 1, 1, 1, 32, 1, 1);
    runTest();
}

TEST_F(ktxTexture2ReadTestRGBA8, Read2D) {
    resize(createFlagBits::eNone, 1, 1, 2, 32, 32, 1);
    runTest();
}

TEST_F(ktxTexture2ReadTestRGBA8, Read3D) {
    resize(createFlagBits::eNone, 1, 1, 3, 32, 32, 32);
    runTest();
}

TEST_F(ktxTexture2ReadTestRGBA8, Read1DMipmap) {
    resize(createFlagBits::eMipmapped, 1, 1, 1, 64, 1, 1);
    runTest();
}

TEST_F(ktxTexture2ReadTestRGBA8, Read2DMipmap) {
    resize(createFlagBits::eMipmapped, 1, 1, 2, 64, 64, 1);
    runTest();
}

TEST_F(ktxTexture2ReadTestRGBA8, Read3DMipmap) {
    resize(createFlagBits::eMipmapped, 1, 1, 3, 64, 64, 32);
    runTest();
}

/////////////////////////////////////////
// ktxTexture2_Deflate tests
////////////////////////////////////////

class ktxTexture2_DeflateTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };

TEST_F(ktxTexture2_DeflateTest, DeflateZstd) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        result = ktxTexture2_DeflateZstd(texture, 22);
        EXPECT_EQ(result, KTX_SUCCESS);

        // Applying another supercompression scheme should return Invalid
        // operation without leaking
        result = ktxTexture2_DeflateZstd(texture, 22);
        EXPECT_EQ(result, KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture2_DeflateTest, DeflateZLIB) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        result = ktxTexture2_DeflateZLIB(texture, 9);
        EXPECT_EQ(result, KTX_SUCCESS);

        // Applying another supercompression scheme should return Invalid
        // operation without leaking
        result = ktxTexture2_DeflateZLIB(texture, 9);
        EXPECT_EQ(result, KTX_INVALID_OPERATION);
    }
}

TEST_F(ktxTexture2_DeflateTest, GetDataSizeUncompressedWithOneBitSamples) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        result = ktxTexture2_DeflateZstd(texture, 3);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);

        ktx_uint8_t* pDeflated;
        ktx_size_t deflatedLen;
        result = ktxTexture2_WriteToMemory(texture, &pDeflated, &deflatedLen);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> deflated{pDeflated, std::free};

        // With bytesPlane0 0, libktx reconstructs it from the samples. With
        // every sample 1 bit long at offset 0 it reconstructed 0, the level
        // alignment of a Zstd texture was then 0, and
        // ktxTexture2_GetDataSizeUncompressed divided by it.
        const KTX_header2* header = reinterpret_cast<const KTX_header2*>(pDeflated);
        ktx_uint32_t* bdfd = reinterpret_cast<ktx_uint32_t*>(
                pDeflated + header->dataFormatDescriptor.byteOffset) + 1;
        KHR_DFDSETVAL(bdfd, BYTESPLANE0, 0);
        for (ktx_uint32_t sample = 0; sample < KHR_DFDSAMPLECOUNT(bdfd); sample++) {
            KHR_DFDSETSVAL(bdfd, sample, BITOFFSET, 0);
            KHR_DFDSETSVAL(bdfd, sample, BITLENGTH, 0);
        }

        ktxTexture* oneBit = nullptr;
        result = ktxTexture_CreateFromMemory(pDeflated, deflatedLen,
                                             KTX_TEXTURE_CREATE_NO_FLAGS,
                                             &oneBit);
        ktxTexture_unique_ptr oneBit_raii{oneBit, ktxTexture_Deleter};
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        // A 1-byte texel block gives the same 4-byte level alignment as the
        // texture's own 4-byte one.
        EXPECT_EQ(ktxTexture_GetDataSizeUncompressed(oneBit),
                  ktxTexture_GetDataSizeUncompressed(ktxTexture(texture)));
    }
}

TEST_F(ktxTexture2_DeflateTest, RejectsSamplesPastBytesPlane0) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        result = ktxTexture2_DeflateZstd(texture, 3);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);

        ktx_uint8_t* pDeflated;
        ktx_size_t deflatedLen;
        result = ktxTexture2_WriteToMemory(texture, &pDeflated, &deflatedLen);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> deflated{pDeflated, std::free};

        // Samples that end past byte 255 give a texel block size that
        // bytesPlane0, an 8-bit field, cannot hold. A sample at bit offset
        // 0xFF00 that is 256 bits long ends at byte 8192, which bytesPlane0
        // would hold as 0: blockSizeInBits and the level alignment of a
        // Zstd texture were then 0, and ktxTexture2_GetDataSizeUncompressed
        // divided by it. One at bit offset 0xFF08 ends at byte 8193, which
        // bytesPlane0 would hold as 1.
        const KTX_header2* header = reinterpret_cast<const KTX_header2*>(pDeflated);
        ktx_uint32_t* bdfd = reinterpret_cast<ktx_uint32_t*>(
                pDeflated + header->dataFormatDescriptor.byteOffset) + 1;
        for (ktx_uint32_t bitOffset : {0xFF00u, 0xFF08u}) {
            KHR_DFDSETVAL(bdfd, BYTESPLANE0, 0);
            for (ktx_uint32_t sample = 0; sample < KHR_DFDSAMPLECOUNT(bdfd); sample++) {
                KHR_DFDSETSVAL(bdfd, sample, BITOFFSET, bitOffset);
                KHR_DFDSETSVAL(bdfd, sample, BITLENGTH, 255);
            }

            ktxTexture* pastPlane = nullptr;
            result = ktxTexture_CreateFromMemory(pDeflated, deflatedLen,
                                                 KTX_TEXTURE_CREATE_NO_FLAGS,
                                                 &pastPlane);
            ktxTexture_unique_ptr pastPlane_raii{pastPlane, ktxTexture_Deleter};
            EXPECT_EQ(result, KTX_FILE_DATA_ERROR)
                << "bit offset " << bitOffset << ": " << ktxErrorString(result);
        }
    }
}

class ktxTexture2_UastcBlockSizeTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };

TEST_F(ktxTexture2_UastcBlockSizeTest, RejectsBlocksThatAreNot16Bytes) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        ktxBasisParams cparams = { };
        cparams.structSize = sizeof(cparams);
        cparams.codec = KTX_BASIS_CODEC_UASTC_LDR_4x4;
        result = ktxTexture2_CompressBasisEx(texture, &cparams);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);

        ktx_uint8_t* pUastc;
        ktx_size_t uastcLen;
        result = ktxTexture2_WriteToMemory(texture, &pUastc, &uastcLen);
        ASSERT_EQ(result, KTX_SUCCESS) << ktxErrorString(result);
        std::unique_ptr<ktx_uint8_t, decltype(std::free)*> uastc{pUastc, std::free};

        const KTX_header2* header = reinterpret_cast<const KTX_header2*>(pUastc);
        ktx_uint32_t* bdfd = reinterpret_cast<ktx_uint32_t*>(
                pUastc + header->dataFormatDescriptor.byteOffset) + 1;
        ASSERT_EQ(KHR_DFDVAL(bdfd, MODEL), (ktx_uint32_t)KHR_DF_MODEL_UASTC);
        ASSERT_EQ(KHR_DFDVAL(bdfd, BYTESPLANE0), 16U);
        ASSERT_EQ(KHR_DFDVAL(bdfd, BYTESPLANE1), 0U);

        ASSERT_EQ(KHR_DFDSVAL(bdfd, 0, BITLENGTH), 127U);

        // The readers of UASTC and the other models below step through the
        // images by the block size from the DFD and read 16-byte blocks
        // wherever that lands. A bytesPlane0 of 0 makes libktx compute the
        // size from the sample, 16 bytes for a bitLength of 127 and 17 for
        // one of 135.
        const struct {
            ktx_uint32_t plane0, plane1, bitLength;
            KTX_error_code expected;
        } cases[] = {
            {17, 0, 127, KTX_FILE_DATA_ERROR},
            {15, 0, 127, KTX_FILE_DATA_ERROR},
            {16, 1, 127, KTX_FILE_DATA_ERROR},
            {0, 0, 135, KTX_FILE_DATA_ERROR},
            {0, 0, 127, KTX_SUCCESS},
            {16, 0, 127, KTX_SUCCESS},
        };
        // The same sizes, on the same data, for the other models whose
        // blocks are 16 bytes.
        const ktx_uint32_t models[] = {
            KHR_DF_MODEL_UASTC, KHR_DF_MODEL_UASTC_HDR_4x4,
            KHR_DF_MODEL_UASTC_HDR_6x6, KHR_DF_MODEL_ASTC,
            KHR_DF_MODEL_BC2, KHR_DF_MODEL_BC3, KHR_DF_MODEL_BC5,
            KHR_DF_MODEL_BC6H, KHR_DF_MODEL_BC7
        };
        for (ktx_uint32_t model : models) {
            KHR_DFDSETVAL(bdfd, MODEL, model);
            for (const auto& c : cases) {
                KHR_DFDSETVAL(bdfd, BYTESPLANE0, c.plane0);
                KHR_DFDSETVAL(bdfd, BYTESPLANE1, c.plane1);
                KHR_DFDSETSVAL(bdfd, 0, BITLENGTH, c.bitLength);
                ktxTexture* loaded = nullptr;
                result = ktxTexture_CreateFromMemory(pUastc, uastcLen,
                                                     KTX_TEXTURE_CREATE_NO_FLAGS,
                                                     &loaded);
                ktxTexture_unique_ptr loaded_raii{loaded, ktxTexture_Deleter};
                EXPECT_EQ(result, c.expected)
                    << "model " << model << ", bytesPlane0 " << c.plane0
                    << ", bytesPlane1 " << c.plane1 << ", bitLength "
                    << c.bitLength << ": " << ktxErrorString(result);
            }
        }
    }
}

/////////////////////////////////////////
// ktxTexture2_BasisCompress tests
////////////////////////////////////////

class ktxTexture2_BasisCompressTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8>  { };

TEST_F(ktxTexture2_BasisCompressTest, Compress) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};

    ktx_uint64_t dataSize;
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        dataSize = texture->dataSize;
        result = ktxTexture2_CompressBasis(texture, 0);
        EXPECT_EQ(result, KTX_SUCCESS);
        EXPECT_EQ(texture->supercompressionScheme, KTX_SS_BASIS_LZ);
        EXPECT_TRUE(texture->_private->_supercompressionGlobalData > (ktx_uint8_t*)0);
        EXPECT_EQ(texture->numLevels, helper.numLevels);
        EXPECT_LT(texture->dataSize, dataSize);
        // How else to test the result?

        result = ktxTexture2_TranscodeBasis(texture, KTX_TTF_BC1_RGB, 0);
        EXPECT_EQ(result, KTX_SUCCESS);
    }
}

TEST(ktxTexture2_TranscodeBasis, MissingAlphaSlices) {
    KTX_error_code result;
    fs::path missing_alpha_slice = ktx2Path;
    missing_alpha_slice.replace_filename(u8"invalid_blze_alpha_slice_missing.ktx2");

    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    ktxTexture2* texture = nullptr;

    result = ktxTexture2_CreateFromNamedFile(
        reinterpret_cast<const char*>(missing_alpha_slice.u8string().c_str()),
        KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &texture);
    texture_raii.reset((ktxTexture*)texture);

    EXPECT_EQ(result, KTX_SUCCESS);
    ASSERT_TRUE(texture != NULL) << "ktxTexture2_CreateFromNamedFile failed: "
                                 << ktxErrorString(result);
    ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

    // This should error out and not leak
    result = ktxTexture2_TranscodeBasis(texture, KTX_TTF_BC1_RGB, 0);
    EXPECT_EQ(result, KTX_FILE_DATA_ERROR);
}

class ktxTexture2_GetNumComponentsTestR8 : public ktxTexture2TestBase<GLubyte, 1, GL_R8> { };
class ktxTexture2_GetNumComponentsTestRG8 : public ktxTexture2TestBase<GLubyte, 2, GL_RG8> { };
class ktxTexture2_GetNumComponentsTestRGB8 : public ktxTexture2TestBase<GLubyte, 3, GL_RGB8> { };
class ktxTexture2_GetNumComponentsTestRGBA8 : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture2_MetadataTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> { };

////////////////////////////////////////////
// ktxTexture2_GetNumComponents tests
///////////////////////////////////////////

TEST_F(ktxTexture2_GetNumComponentsTestR8, Uncompressed) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 1U);
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestR8, BasisLZ) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 1U);
        ktxTexture2_CompressBasis(texture, 0);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestR8, UASTC) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxBasisParams cparams = { };

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 1U);
        cparams.codec = KTX_BASIS_CODEC_UASTC_LDR_4x4;
        ktxTexture2_CompressBasisEx(texture, &cparams);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRG8, Uncompressed) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 2U);
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRG8, BasisLZ) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 2U);
        ktxTexture2_CompressBasis(texture, 0);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRG8, UASTC) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxBasisParams cparams = { };

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 2U);
        cparams.codec = KTX_BASIS_CODEC_UASTC_LDR_4x4;
        ktxTexture2_CompressBasisEx(texture, &cparams);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGB8, Uncompressed) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 3U);
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGB8, BasisLZ) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 3U);
        ktxTexture2_CompressBasis(texture, 0);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGB8, UASTC) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxBasisParams cparams = { };

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 3U);
        cparams.codec = KTX_BASIS_CODEC_UASTC_LDR_4x4;
        ktxTexture2_CompressBasisEx(texture, &cparams);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGBA8, Uncompressed) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 4U);
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGBA8, BasisLZ) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 4U);
        ktxTexture2_CompressBasis(texture, 0);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_GetNumComponentsTestRGBA8, UASTC) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;
    ktxBasisParams cparams = { };

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t components = ktxTexture2_GetNumComponents(texture);
        EXPECT_EQ(components, 4U);
        cparams.codec = KTX_BASIS_CODEC_UASTC_LDR_4x4;
        ktxTexture2_CompressBasisEx(texture, &cparams);
        EXPECT_EQ(components, ktxTexture2_GetNumComponents(texture));
    }
}

TEST_F(ktxTexture2_MetadataTest, EmptyValue) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> newMemFile_raii{nullptr, std::free};

    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        result = ktxHashList_AddKVPair(&texture->kvDataHead,
                                       "MSCtestKey", 0, nullptr);
        EXPECT_EQ(result, KTX_SUCCESS);

        ktx_size_t newMemFileLen;
        ktx_uint8_t* newMemFile = nullptr;
        result = ktxTexture_WriteToMemory(ktxTexture(texture), &newMemFile,
                                          &newMemFileLen);
        newMemFile_raii.reset(newMemFile);

        EXPECT_EQ(result, KTX_SUCCESS);

        texture_raii.reset(nullptr);
        result = ktxTexture2_CreateFromMemory(newMemFile, newMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t valueLen;
        ktx_uint8_t* value;
        result = ktxHashList_FindValue(&texture->kvDataHead,
                                      "MSCtestKey", &valueLen, (void**)&value);
        EXPECT_EQ(result, KTX_SUCCESS);
        EXPECT_EQ(valueLen, 0U);
        EXPECT_EQ(value, nullptr);
    }
}

#if defined(TestNoMetadata)
TEST_F(ktxTexture2_MetadataTest, NoMetadata) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> newMemFile_raii{nullptr, std::free};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktxHashList_Destruct(&texture->kvDataHead);
        ktxTexture(texture)->kvDataHead = nullptr;
        ktxTexture(texture)->kvDataLen = 0;


        ktx_size_t newMemFileLen;
        ::__disableWriterMetadata__ = KTX_TRUE;
        ktx_uint8_t* newMemFile = nullptr;
        result = ktxTexture_WriteToMemory(ktxTexture(texture), &newMemFile,
                                          &newMemFileLen);
        newMemFile_raii.reset(newMemFile);
        ::__disableWriterMetadata__ = KTX_FALSE;
        EXPECT_EQ(result, KTX_SUCCESS);

        result = ktxTexture2_CreateFromMemory(newMemFile, newMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t valueLen;
        ktx_uint8_t* value;
        EXPECT_EQ(result, KTX_SUCCESS);
        EXPECT_EQ(texture->kvDataLen, 0U);
        EXPECT_EQ(texture->kvDataHead, nullptr);
    }
}
#endif

TEST_F(ktxTexture2_MetadataTest, NoLibVersionDupOnMultipleWrites) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        const ktx_uint32_t iterations = 2;
        ktx_size_t newMemFileLens[iterations];
        std::vector<std::unique_ptr<ktx_uint8_t, decltype(std::free)*>> newMemFiles;
        newMemFiles.reserve(iterations);
        for (uint32_t i = 0; i < iterations; i++) {
            ktx_uint8_t* newMemFile = nullptr;
            result = ktxTexture_WriteToMemory(ktxTexture(texture),
                                              &newMemFile,
                                              &newMemFileLens[i]);
            newMemFiles.emplace_back(newMemFile, std::free);
            EXPECT_EQ(result, KTX_SUCCESS);
        }
        for (uint32_t i = 1; i < iterations; i++) {
            EXPECT_EQ(newMemFileLens[i-1], newMemFileLens[i]);
        }

        std::string writers[iterations];
        for (uint32_t i = 0; i < iterations; i++) {
            ktx_uint32_t valueLen;
            ktx_uint8_t* value;
            texture_raii.reset(nullptr);
            result = ktxTexture2_CreateFromMemory(newMemFiles[i].get(),
                                                  newMemFileLens[i],
                                                  KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                  &texture);
            texture_raii.reset((ktxTexture*)texture);

            EXPECT_EQ(result, KTX_SUCCESS);
            ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                         << ktxErrorString(result);
            ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

            result = ktxHashList_FindValue(&texture->kvDataHead,
                                          "KTXwriter",
                                          &valueLen, (void**)&value);
            EXPECT_EQ(result, KTX_SUCCESS);
            // We want ktxWriteTo* to NUL terminate the value when adding
            // the libktx version.
            ASSERT_TRUE(value[valueLen-1] == '\0')
                        << "KTXwriter not NUL terminated";
            writers[i] = (char*)value;
        }

        for (uint32_t i = 1; i < iterations; i++) {
            // This is a valid test because we know all our calls to libktx
            // use the same version of libktx.
            EXPECT_EQ(0, writers[i-1].compare(writers[i]));
        }
    }
}

TEST_F(ktxTexture2_MetadataTest, LibVersionUpdatedCorrectly) {
    ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
    std::unique_ptr<ktx_uint8_t, decltype(std::free)*> newMemFile_raii{nullptr, std::free};
    KTX_error_code result;

    if (ktxMemFile != nullptr) {
        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        ktx_uint32_t curWriterLen;
        ktx_uint8_t* curWriterVal;
        result = ktxHashList_FindValue(&texture->kvDataHead,
                                       "KTXwriter",
                                        &curWriterLen, (void**)&curWriterVal);
        EXPECT_EQ(result, KTX_SUCCESS);
        // We want ktxWriteTo* to NUL terminate the value when adding
        // the libktx version.
        ASSERT_TRUE(curWriterVal[curWriterLen-1] == '\0')
                    << "KTXwriter not NUL terminated";
        // The pointer returned by FindValue becomes invalid when the texture
        // is destroyed hence saving to this string. -1 to omit the terminator.
        std::string curWriter((char*)curWriterVal, curWriterLen-1);
        std::string writer(curWriter);
        size_t slash_pos = writer.find_last_of('/');
        ASSERT_TRUE(slash_pos != std::string::npos)
                    << "KTXwriter does not have lib version.";
        writer.replace(slash_pos + 2, std::string::npos, "libktx v3.0.0");
        result = ktxHashList_AddKVPair(&texture->kvDataHead,
                                       "KTXwriter",
                                       (ktx_uint32_t)writer.length(),
                                       writer.c_str());
        EXPECT_EQ(result, KTX_SUCCESS);


        ktx_size_t newMemFileLen;
        ktx_uint8_t* newMemFile = nullptr;
        result = ktxTexture_WriteToMemory(ktxTexture(texture),
                                          &newMemFile,
                                          &newMemFileLen);
        newMemFile_raii.reset(newMemFile);
        EXPECT_EQ(result, KTX_SUCCESS);

        ktx_uint32_t newWriterLen;
        ktx_uint8_t* newWriterVal;
        texture_raii.reset(nullptr);
        result = ktxTexture2_CreateFromMemory(newMemFile,
                                              newMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                              &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                     << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        result = ktxHashList_FindValue(&texture->kvDataHead,
                                       "KTXwriter",
                                        &newWriterLen, (void**)&newWriterVal);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_TRUE(newWriterVal[newWriterLen-1] == '\0')
                    << "KTXwriter not NUL terminated";

        EXPECT_EQ(0, curWriter.compare((char *)newWriterVal));
    }
}

////////////////////////////////////////////
// Unicode file name tests
///////////////////////////////////////////

fs::path unicodePath;

TEST(UnicodeFileNames, CreateFrom) {
    std::vector<std::u8string> ktxFileSet = {
        u8"hűtő.ktx",
        u8"نَسِيج.ktx",
        u8"テクスチャ.ktx",
        u8"质地.ktx",
        u8"조직.ktx",
    };
    std::vector<std::u8string> ktx2FileSet = {
        u8"hűtő.ktx2",
        u8"نَسِيج.ktx2",
        u8"テクスチャ.ktx2",
        u8"质地.ktx2",
        u8"조직.ktx2",
        u8"hűtő_zstd.ktx2",
        u8"نَسِيج_zstd.ktx2",
        u8"テクスチャ_zstd.ktx2",
        u8"质地_zstd.ktx2",
        u8"조직_zstd.ktx2"
    };

    auto checkCreation = [](const fs::path file, bool ktx) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        ktxTexture* texture = nullptr;
        ktx_error_code_e result;
        result =
            ktxTexture_CreateFromNamedFile(reinterpret_cast<const char*>(file.u8string().c_str()),
                                           KTX_TEXTURE_CREATE_NO_FLAGS, &texture);
        texture_raii.reset(texture);

        EXPECT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture_CreateFromNamedFile \"{}\" failed: {}",
                      from_u8string(file.u8string()), ktxErrorString(result));
        EXPECT_NE(texture, (ktxTexture*)0);

        texture_raii.reset(nullptr);

        if (ktx) {
            result = ktxTexture1_CreateFromNamedFile(
                reinterpret_cast<const char*>(file.u8string().c_str()), KTX_TEXTURE_CREATE_NO_FLAGS,
                (ktxTexture1**)&texture);
        } else {
            result = ktxTexture2_CreateFromNamedFile(
                reinterpret_cast<const char*>(file.u8string().c_str()), KTX_TEXTURE_CREATE_NO_FLAGS,
                (ktxTexture2**)&texture);
        }
        texture_raii.reset(texture);

        EXPECT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture{}_CreateFromNamedFile \"{}\" failed: {}",
                           ktx ? 1 : 2, from_u8string(file.u8string()), ktxErrorString(result));
        EXPECT_NE(texture, (ktxTexture*)0);
    };

    std::vector<std::u8string>::const_iterator it;
    for (it = ktxFileSet.begin(); it < ktxFileSet.end(); it++) {
        fs::path filePath = unicodePath;
        filePath.replace_filename(*it);
        checkCreation(filePath, true);
    }
    for (it = ktx2FileSet.begin(); it < ktx2FileSet.end(); it++) {
        fs::path filePath = unicodePath;
        filePath.replace_filename(*it);
        checkCreation(filePath, false);
    }
}

// The ASTC encoder and decoder are heavily tested elsewhere hence the focus
// of these tests is the mechanics of encoding and decoding a ktxTexture2
// and the resulting changes to the ktxTexture2 object.

//------------------------------------------------------------
// Template for base fixture for ASTC encode and decode tests.
//------------------------------------------------------------

template<typename component_type, ktx_uint32_t numComponents,
         GLenum internalformat>
class ktxTexture2AstcLdrEncodeDecodeTestBase
      : public ktxTexture2TestBase<component_type, numComponents, internalformat> {

  protected:
    using ktxTextureTestBase<component_type, numComponents, internalformat>::helper;
    using ktxTextureTestBase<component_type, numComponents, internalformat>::ktxMemFile;
    using ktxTextureTestBase<component_type, numComponents, internalformat>::ktxMemFileLen;

  public:
    void runTest(ktx_pack_astc_block_dimension_e blockDimension, std::string testname) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;
        auto tmpDir = fs::temp_directory_path();

        // make sure that each test instance has a different input/output and ktxdiff.txt filenames otherwise
        // running tests in parallel may fail (e.g., ctest -j8)
        fs::path original = tmpDir / format("{}_original.ktx2", testname);
        fs::path decoded = tmpDir / format("{}_decoded.ktx2", testname);
        fs::path ktxdiffOut = tmpDir / format("{}_ktxdiff.txt", testname);

        if (ktxMemFile != nullptr) {
            ktxTexture2* texture = nullptr;
            result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                                  KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                  &texture);
            texture_raii.reset((ktxTexture*)texture);

            EXPECT_EQ(result, KTX_SUCCESS);
            ASSERT_TRUE(texture != NULL) << "ktxTexture_CreateFromMemory failed: "
                                         << ktxErrorString(result);
            ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

            result = ktxTexture2_WriteToNamedFile(texture, original.string().c_str());
            ASSERT_TRUE(result == KTX_SUCCESS);

            auto depth = texture->baseDepth;
            auto height = texture->baseHeight;
            auto width = texture->baseWidth;
            auto dataSize = texture->dataSize;

            ASSERT_TRUE(depth == 1);

            ktxAstcParams params;
            params.structSize = sizeof(params);
            params.threadCount = 1;
            params.blockDimension = blockDimension;
            params.mode = KTX_PACK_ASTC_ENCODER_MODE_DEFAULT;
            params.qualityLevel = KTX_PACK_ASTC_QUALITY_LEVEL_FAST;
            params.normalMap = false;
            params.perceptual = false;
            params.inputSwizzle[0] = 'R';
            params.inputSwizzle[1] = 'G';
            params.inputSwizzle[2] = 'B';
            params.inputSwizzle[3] = 'A';
            result = ktxTexture2_CompressAstcEx(texture, &params);

            EXPECT_EQ(result, KTX_SUCCESS);
            VkFormat expectedFormat = blockDimensionToFormat(blockDimension);
            // Oops! Maybe it was a mistake to define texture.vkFormat as unsigned.
            EXPECT_TRUE(texture->vkFormat == (ktx_uint32_t)expectedFormat);

            uint32_t* pBdb = texture->pDfd+1;
            if (isFormatFloat()) {
                EXPECT_TRUE(KHR_DFDSVAL(pBdb, 1, QUALIFIERS) & KHR_DF_SAMPLE_DATATYPE_FLOAT);
                EXPECT_TRUE(KHR_DFDSVAL(pBdb, 1, QUALIFIERS) & KHR_DF_SAMPLE_DATATYPE_SIGNED);
            } else if (isFormatSrgb()) {
                EXPECT_TRUE(KHR_DFDVAL(pBdb, TRANSFER) == KHR_DF_TRANSFER_SRGB);
            }
            khr_df_model_e model = static_cast<khr_df_model_e>(KHR_DFDVAL(pBdb, MODEL));
            EXPECT_EQ(model, KHR_DF_MODEL_ASTC);
            EXPECT_EQ(texture->supercompressionScheme, KTX_SS_NONE);
            EXPECT_TRUE(texture->_private->_supercompressionGlobalData == (ktx_uint8_t*)0);
            EXPECT_EQ(texture->numLevels, helper.numLevels);
            EXPECT_EQ(texture->baseDepth, depth);
            EXPECT_EQ(texture->baseHeight, height);
            EXPECT_EQ(texture->baseWidth, width);
            EXPECT_LT(texture->dataSize, dataSize);

            result = ktxTexture2_DecodeAstc(texture);
            EXPECT_EQ(result, KTX_SUCCESS);
            if (isFormatFloat())
                EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R16G16B16A16_SFLOAT);
            else if (isFormatSrgb())
                EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R8G8B8A8_SRGB);
            else
                EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R8G8B8A8_UNORM);
            model = static_cast<khr_df_model_e>(KHR_DFDVAL(texture->pDfd+1, MODEL));
            EXPECT_EQ(model, KHR_DF_MODEL_RGBSDA);
            EXPECT_EQ(depth, texture->baseDepth);
            result = ktxTexture2_WriteToNamedFile(texture, decoded.string().c_str());
            int status;
            if constexpr (internalformat != (GLenum)GL_RGB8 && internalformat != (GLenum)GL_SRGB8) {
                std::string command = (ktxdiffPath.string());
                command += " " + original.string() + " " + decoded.string() + " 0.01 > " + ktxdiffOut.string();
                status = std::system(command.c_str());
            } else {
                // ASTC formats always decode to a 4-component format as there is no way to
                // tell prior to decode if any blocks have an alpha channel. Since we don't
                // have a command comparing only some components of the image data, we can't
                // test for a data match.
                status = 0;
            }
            EXPECT_EQ(status, 0);
            EXPECT_EQ(texture->baseHeight, height);
            EXPECT_EQ(texture->baseWidth, width);
            if (status != 0) {
                std::cout << std::ifstream(ktxdiffOut).rdbuf();
            }
            if (fs::exists(original)) fs::remove(original);
            if (fs::exists(decoded)) fs::remove(decoded);
            if (fs::exists(ktxdiffOut)) fs::remove(ktxdiffOut);
        }
    }
  protected:
    bool isFormatFloat() {
        // Test does not yet support float formats
        return false;
    }

    bool isFormatSrgb() {
        switch(internalformat) {
            case GL_SRGB8_ALPHA8: [[fallthrough]];
            case GL_SRGB8:
                return true;
            default:
                return false;
        }
    }

    VkFormat blockDimensionToFormat(ktx_pack_astc_block_dimension_e blockDimension) {
        if (isFormatSrgb())
            return blockDimensionToSrgbFormat(blockDimension);
        else
            return blockDimensionToUnormFormat(blockDimension);
    }

    VkFormat blockDimensionToSrgbFormat(ktx_pack_astc_block_dimension_e blockDimension) {
        switch(blockDimension) {
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4: return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x4: return VK_FORMAT_ASTC_5x4_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5: return VK_FORMAT_ASTC_5x5_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x5: return VK_FORMAT_ASTC_6x5_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6: return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x5: return VK_FORMAT_ASTC_8x5_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x6: return VK_FORMAT_ASTC_8x6_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x5: return VK_FORMAT_ASTC_10x5_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x6: return VK_FORMAT_ASTC_10x6_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x8:  return VK_FORMAT_ASTC_8x8_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x8: return VK_FORMAT_ASTC_10x8_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x10: return VK_FORMAT_ASTC_10x10_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_12x10: return VK_FORMAT_ASTC_12x10_SRGB_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_12x12: return VK_FORMAT_ASTC_12x12_SRGB_BLOCK;
            // 3D formats
            case KTX_PACK_ASTC_BLOCK_DIMENSION_3x3x3: return VK_FORMAT_ASTC_3x3x3_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x3x3: return VK_FORMAT_ASTC_4x3x3_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4x3: return VK_FORMAT_ASTC_4x4x3_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4x4: return VK_FORMAT_ASTC_4x4x4_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x4x4: return VK_FORMAT_ASTC_5x4x4_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5x4: return VK_FORMAT_ASTC_5x5x4_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5x5: return VK_FORMAT_ASTC_5x5x5_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x5x5: return VK_FORMAT_ASTC_6x5x5_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6x5: return VK_FORMAT_ASTC_6x6x5_SRGB_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6x6: return VK_FORMAT_ASTC_6x6x6_SRGB_BLOCK_EXT;
            default: return VK_FORMAT_UNDEFINED;
        };
    }

    VkFormat blockDimensionToUnormFormat(ktx_pack_astc_block_dimension_e blockDimension) {
        switch(blockDimension) {
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x4: return VK_FORMAT_ASTC_5x4_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5: return VK_FORMAT_ASTC_5x5_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x5: return VK_FORMAT_ASTC_6x5_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6: return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x5: return VK_FORMAT_ASTC_8x5_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x6: return VK_FORMAT_ASTC_8x6_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x5: return VK_FORMAT_ASTC_10x5_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x6: return VK_FORMAT_ASTC_10x6_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_8x8:  return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x8: return VK_FORMAT_ASTC_10x8_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_10x10: return VK_FORMAT_ASTC_10x10_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_12x10: return VK_FORMAT_ASTC_12x10_UNORM_BLOCK;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_12x12: return VK_FORMAT_ASTC_12x12_UNORM_BLOCK;
            // 3D formats
            case KTX_PACK_ASTC_BLOCK_DIMENSION_3x3x3: return VK_FORMAT_ASTC_3x3x3_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x3x3: return VK_FORMAT_ASTC_4x3x3_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4x3: return VK_FORMAT_ASTC_4x4x3_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_4x4x4: return VK_FORMAT_ASTC_4x4x4_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x4x4: return VK_FORMAT_ASTC_5x4x4_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5x4: return VK_FORMAT_ASTC_5x5x4_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_5x5x5: return VK_FORMAT_ASTC_5x5x5_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x5x5: return VK_FORMAT_ASTC_6x5x5_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6x5: return VK_FORMAT_ASTC_6x6x5_UNORM_BLOCK_EXT;
            case KTX_PACK_ASTC_BLOCK_DIMENSION_6x6x6: return VK_FORMAT_ASTC_6x6x6_UNORM_BLOCK_EXT;
            default: return VK_FORMAT_UNDEFINED;
        };
    }
};

// Test fixtures for ASTC encode and decode tests.

class ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_UNORM
    : public ktxTexture2AstcLdrEncodeDecodeTestBase<GLubyte, 4, GL_RGBA8> { };
class ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_SRGB
    : public ktxTexture2AstcLdrEncodeDecodeTestBase<GLubyte, 4, GL_SRGB8_ALPHA8> { };
class ktxTexture2_AstcLdrEncodeDecodeTestRGB8_UNORM
    : public ktxTexture2AstcLdrEncodeDecodeTestBase<GLubyte, 4, GL_RGB8> { };
class ktxTexture2_AstcLdrEncodeDecodeTestRGB8_SRGB
    : public ktxTexture2AstcLdrEncodeDecodeTestBase<GLubyte, 4, GL_SRGB8> { };

////////////////////////////////////////////
// ASTC encode & decode tests
///////////////////////////////////////////

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_UNORM, CompressToAstc4x4LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_4x4, "Compress_RGBA8_UNORM_ToAstc4x4LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_SRGB, CompressToAstc4x4LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_4x4, "Compress_RGBA8_SRGB_ToAstc4x4LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGB8_UNORM, CompressToAstc4x4LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_4x4, "Compress_RGB8_UNORM_ToAstc4x4LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGB8_SRGB, CompressToAstc4x4LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_4x4, "Compress_RGB8_SRGB_ToAstc4x4LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_UNORM, CompressToAstc8x5LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_8x5, "Compress_RGBA8_UNORM_ToAstc8x5LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_SRGB, CompressToAstc8x5LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_8x5, "Compress_RGBA8_SRGB_ToAstc8x5LdrThenDecode");
}
TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_UNORM, CompressToAstc12x12LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_12x12, "Compress_RGBA8_UNORM_ToAstc12x12LdrThenDecode");
}

TEST_F(ktxTexture2_AstcLdrEncodeDecodeTestRGBA8_SRGB, CompressToAstc12x12LdrThenDecode) {
    runTest(KTX_PACK_ASTC_BLOCK_DIMENSION_12x12, "Compress_RGBA8_SRGB_ToAstc12x12LdrThenDecode");
}

//-------------------------------------------------
// Template for base fixture for ASTC decode tests.
//-------------------------------------------------

//template<typename component_type, ktx_uint32_t numComponents>
class ktxTexture2AstcDecodeTestBase : public ::testing::Test {

  public:
    void runTest(const std::u8string& astcFileName) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;

        fs::path astcPath = ktx2Path;
        astcPath.replace_filename(astcFileName);

        ktxTexture2* texture = nullptr;
        result = ktxTexture2_CreateFromNamedFile(
            reinterpret_cast<const char*>(astcPath.u8string().c_str()),
            KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
            &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture2_CreateFromNamedFile \"{}\" failed: {}",
                      from_u8string(astcPath.u8string()), ktxErrorString(result));
        ASSERT_NE(texture, nullptr);

        // Check the input file is valid ASTC
        ASSERT_TRUE(ktxTexture2_GetColorModel_e(texture) == KHR_DF_MODEL_ASTC);
        ASSERT_TRUE(texture->isCompressed);
        ASSERT_FALSE(ktxTexture2_NeedsTranscoding(texture));
        ASSERT_TRUE(texture->pDfd != nullptr);

        auto height = texture->baseHeight;
        auto width = texture->baseWidth;
        auto depth = texture->baseDepth;
        ASSERT_TRUE(depth == 1);
        auto numLayers = texture->numLayers;
        auto isArray = texture->isArray;
        auto isHdr = ktxTexture2_IsHDR(texture);
        auto isPremultipliedAlpha = ktxTexture2_GetPremultipliedAlpha(texture);
        uint32_t* pBdb = texture->pDfd+1;
        auto isFloat = (KHR_DFDSVAL(pBdb, 0, QUALIFIERS) & KHR_DF_SAMPLE_DATATYPE_FLOAT) != 0U;
        //auto isSigned = KHR_DFDSVAL(pBdb, 0, QUALIFIERS) & KHR_DF_SAMPLE_DATATYPE_SIGNED;
        auto isSrgb = KHR_DFDVAL(pBdb, TRANSFER) == KHR_DF_TRANSFER_SRGB;

        EXPECT_FALSE(isSrgb && isFloat);

        result = ktxTexture2_DecodeAstc(texture);

        EXPECT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture2_DecodeAstc failed: {}", ktxErrorString(result));
        // Get the pointer to the updated DFD
        ASSERT_FALSE(ktxTexture2_NeedsTranscoding(texture));
        ASSERT_FALSE(texture->isCompressed);
        ASSERT_TRUE(texture->pDfd != nullptr);
        pBdb = texture->pDfd+1;
        if (isFloat) {
            EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R16G16B16A16_SFLOAT);
            EXPECT_NE((KHR_DFDSVAL(pBdb, 1, QUALIFIERS) & KHR_DF_SAMPLE_DATATYPE_FLOAT), 0U);
            EXPECT_FALSE(KHR_DFDVAL(pBdb, TRANSFER) == KHR_DF_TRANSFER_SRGB);
        } else if (isSrgb)
            EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R8G8B8A8_SRGB);
        else
            EXPECT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R8G8B8A8_UNORM);

        khr_df_model_e model = static_cast<khr_df_model_e>(KHR_DFDVAL(texture->pDfd+1, MODEL));
        EXPECT_EQ(model, KHR_DF_MODEL_RGBSDA);
        EXPECT_EQ(height, texture->baseHeight);
        EXPECT_EQ(width, texture->baseWidth);
        EXPECT_EQ(depth, texture->baseDepth);
        EXPECT_EQ(numLayers, texture->numLayers);
        EXPECT_EQ(isArray, texture->isArray);
        EXPECT_EQ(isHdr, ktxTexture2_IsHDR(texture));
        EXPECT_EQ(isPremultipliedAlpha, ktxTexture2_GetPremultipliedAlpha(texture));
    }
  protected:
    bool isFormatFloat() {
        // Test does not yet support float formats
        return false;
    }
};

// Test fixtures for ASTC encode and decode tests.

////////////////////////////////////////////
// ASTC encode & decode tests
///////////////////////////////////////////

TEST_F(ktxTexture2AstcDecodeTestBase, Decode_astc_8x8_unorm_array_7) {
    runTest(u8"astc_8x8_unorm_array_7.ktx2");
}

<<<<<<< HEAD
//------------------------------------------------------------
// Template for base fixture for BCn encode and decode tests.
//------------------------------------------------------------
=======
////////////////////////////////////////////
// ktxPrintKTX2Info tests
///////////////////////////////////////////

// The sizes of the blocks of a KTX 2 file come from its header. The info
// printers must check them before allocating or reading a block.
class ktxPrintKTX2InfoTest : public ktxTexture2TestBase<GLubyte, 4, GL_RGBA8> {
  protected:
    // A copy of the test file, for damaging its header.
    std::vector<ktx_uint8_t> copyOfFile() const {
        return std::vector<ktx_uint8_t>(ktxMemFile.get(),
                                        ktxMemFile.get() + ktxMemFileLen);
    }

    // The bytes of the vector are not a KTX_header2 object, so the header
    // is copied out of the file and back.
    static KTX_header2 header(const std::vector<ktx_uint8_t>& file) {
        KTX_header2 header;
        memcpy(&header, file.data(), sizeof(header));
        return header;
    }

    static void setHeader(std::vector<ktx_uint8_t>& file, const KTX_header2& header) {
        memcpy(file.data(), &header, sizeof(header));
    }

    static KTX_error_code printText(const std::vector<ktx_uint8_t>& file) {
        testing::internal::CaptureStdout();
        KTX_error_code result = ktxPrintKTX2InfoTextForMemory(file.data(), file.size());
        testing::internal::GetCapturedStdout();
        return result;
    }

    static KTX_error_code printJSON(const std::vector<ktx_uint8_t>& file) {
        testing::internal::CaptureStdout();
        KTX_error_code result = ktxPrintKTX2InfoJSONForMemory(file.data(), file.size(),
                                                              0, 4, false);
        testing::internal::GetCapturedStdout();
        return result;
    }
};

TEST_F(ktxPrintKTX2InfoTest, PrintsTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    EXPECT_EQ(printText(file), KTX_SUCCESS);
    EXPECT_EQ(printJSON(file), KTX_SUCCESS);
}

// 24 times a levelCount of 0xC0000000 was computed in 32 bits, wrapped to 0,
// and the printers printed the level index from an empty buffer.
TEST_F(ktxPrintKTX2InfoTest, LevelIndexLongerThanTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    auto damaged = header(file);
    damaged.levelCount = 0xC0000000;
    setHeader(file, damaged);
    EXPECT_EQ(printText(file), KTX_FILE_UNEXPECTED_EOF);
    EXPECT_EQ(printJSON(file), KTX_FILE_UNEXPECTED_EOF);
}

// The text printer read the 4-byte dfdTotalSize from a DFD of 1 byte.
TEST_F(ktxPrintKTX2InfoTest, DFDShorterThanDfdTotalSize) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    auto damaged = header(file);
    damaged.dataFormatDescriptor.byteLength = 1;
    setHeader(file, damaged);
    EXPECT_EQ(printText(file), KTX_FILE_DATA_ERROR);
    EXPECT_EQ(printJSON(file), KTX_FILE_DATA_ERROR);
}

TEST_F(ktxPrintKTX2InfoTest, KVDLongerThanTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    auto damaged = header(file);
    ASSERT_NE(damaged.keyValueData.byteLength, 0u);
    damaged.keyValueData.byteLength = 0xFFFFFFFF;
    setHeader(file, damaged);
    EXPECT_EQ(printText(file), KTX_FILE_UNEXPECTED_EOF);
    EXPECT_EQ(printJSON(file), KTX_FILE_UNEXPECTED_EOF);
}

// A supercompression global data length that cannot be allocated failed
// with KTX_OUT_OF_MEMORY, or, under AddressSanitizer, aborted.
TEST_F(ktxPrintKTX2InfoTest, SGDLongerThanTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    auto damaged = header(file);
    damaged.supercompressionScheme = KTX_SS_BASIS_LZ;
    damaged.supercompressionGlobalData.byteOffset = file.size();
    damaged.supercompressionGlobalData.byteLength = UINT64_C(1) << 62;
    setHeader(file, damaged);
    EXPECT_EQ(printText(file), KTX_FILE_UNEXPECTED_EOF);
    EXPECT_EQ(printJSON(file), KTX_FILE_UNEXPECTED_EOF);
}

////////////////////////////////////////////
// ktxPrintInfo tests for KTX 1 files
///////////////////////////////////////////

// The KTX 1 printer reads the key/value data and the image sizes and skips
// the images. For a file shorter than they say it must print what it read, as
// it does for the whole file, and return an error.
class ktxPrintKTX1InfoTest : public ktxTexture1TestBase {
  protected:
    std::vector<ktx_uint8_t> copyOfFile() const {
        return std::vector<ktx_uint8_t>(ktxMemFile.get(),
                                        ktxMemFile.get() + ktxMemFileLen);
    }

    // The first size bytes of a file, as a stream that can skip past its
    // end, as seeking the std::filebuf of ktx info can. Only the checks of
    // the printer find that the file is short.
    struct SeekingStream {
        const ktx_uint8_t* bytes;
        ktx_size_t size;
        ktx_size_t pos = 0;
        ktxStream stream{};

        SeekingStream(const SeekingStream&) = delete;
        SeekingStream(const std::vector<ktx_uint8_t>& file, ktx_size_t size)
            : bytes(file.data()), size(size) {
            stream.type = eStreamTypeCustom;
            stream.data.custom_ptr.address = this;
            stream.read = [](ktxStream* str, void* dst, ktx_size_t count) -> KTX_error_code {
                auto self = static_cast<SeekingStream*>(str->data.custom_ptr.address);
                if (self->pos > self->size || count > self->size - self->pos)
                    return KTX_FILE_UNEXPECTED_EOF;
                memcpy(dst, self->bytes + self->pos, count);
                self->pos += count;
                return KTX_SUCCESS;
            };
            stream.skip = [](ktxStream* str, ktx_size_t count) -> KTX_error_code {
                static_cast<SeekingStream*>(str->data.custom_ptr.address)->pos += count;
                return KTX_SUCCESS;
            };
            stream.getpos = [](ktxStream* str, ktx_off_t* const offset) -> KTX_error_code {
                *offset = static_cast<SeekingStream*>(str->data.custom_ptr.address)->pos;
                return KTX_SUCCESS;
            };
            stream.getsize = [](ktxStream* str, ktx_size_t* const size) -> KTX_error_code {
                *size = static_cast<SeekingStream*>(str->data.custom_ptr.address)->size;
                return KTX_SUCCESS;
            };
        }
    };

    static void expectTruncated(const std::vector<ktx_uint8_t>& file,
                                ktx_size_t truncatedSize,
                                const std::string& expected) {
        SCOPED_TRACE("truncated to " + std::to_string(truncatedSize) + " bytes");
        ASSERT_LT(truncatedSize, file.size());

        // Both APIs see only the prefix, even though file still holds all
        // the bytes of the complete fixture.
        testing::internal::CaptureStdout();
        KTX_error_code result = ktxPrintInfoForMemory(file.data(), truncatedSize);
        std::string printed = testing::internal::GetCapturedStdout();
        EXPECT_EQ(result, KTX_FILE_UNEXPECTED_EOF) << "memory";
        EXPECT_EQ(printed, expected) << "memory";

        SeekingStream stream(file, truncatedSize);
        testing::internal::CaptureStdout();
        result = ktxPrintKTX1InfoTextForStream(&stream.stream);
        printed = testing::internal::GetCapturedStdout();
        EXPECT_EQ(result, KTX_FILE_UNEXPECTED_EOF) << "stream";
        EXPECT_EQ(printed, expected) << "stream";
    }

    // Check incomplete imageSize fields and representative truncations in
    // every face, including the last one. The printers must keep the header,
    // key/value data and each level size read before reaching the short data.
    static void expectShortInTheImages(const std::vector<ktx_uint8_t>& file) {
        KTX_header header;
        memcpy(&header, file.data(), sizeof(header));
        const ktx_size_t imagesStart = sizeof(header) + header.bytesOfKeyValueData;
        ASSERT_LT(imagesStart, file.size());
        const ktx_uint32_t numFaces =
            header.numberOfFaces == 6 && header.numberOfArrayElements == 0 ? 6 : 1;

        testing::internal::CaptureStdout();
        const KTX_error_code result = ktxPrintInfoForMemory(file.data(), file.size());
        const std::string whole = testing::internal::GetCapturedStdout();
        ASSERT_EQ(result, KTX_SUCCESS);
        // Use the complete file only as the reference for the unchanged
        // header and key/value text. Build the expected level lines from
        // the fixture's imageSize fields, not from the printer's output.
        const std::string sizesHeading = "Data Sizes (bytes)\n------------------\n";
        const size_t headingStart = whole.find(sizesHeading);
        ASSERT_NE(headingStart, std::string::npos);
        std::string expected = whole.substr(0, headingStart + sizesHeading.size());

        ktx_size_t pos = imagesStart;
        for (ktx_uint32_t level = 0; level < header.numberOfMipLevels; level++) {
            SCOPED_TRACE("level " + std::to_string(level));
            ktx_uint32_t imageSize;
            ASSERT_LE(pos + sizeof(imageSize), file.size());
            memcpy(&imageSize, file.data() + pos, sizeof(imageSize));
            ASSERT_GT(imageSize, 0u);

            // Zero to three bytes of the four-byte size field: this level
            // cannot be printed yet.
            for (ktx_size_t bytesRead = 0; bytesRead < sizeof(imageSize); bytesRead++) {
                expectTruncated(file, pos + bytesRead, expected);
            }
            pos += sizeof(imageSize);
            expected += "Level " + std::to_string(level) + ": "
                      + std::to_string((ktx_uint64_t)imageSize * numFaces) + "\n";

            for (ktx_uint32_t face = 0; face < numFaces; face++) {
                SCOPED_TRACE("face " + std::to_string(face));
                ASSERT_LE(pos + imageSize, file.size());
                // No bytes, half the face, or only its final byte missing.
                // The size field is complete, so its line must be printed.
                for (ktx_size_t truncatedSize : {pos, pos + imageSize / 2,
                                                pos + imageSize - 1}) {
                    expectTruncated(file, truncatedSize, expected);
                }
                pos += imageSize;
            }
        }
        EXPECT_EQ(pos, file.size());
    }

    // A non-array cube map with the levels of a 2D file as each face. The
    // images of the test file need no padding.
    static std::vector<ktx_uint8_t> cubeMapOf(const std::vector<ktx_uint8_t>& file) {
        KTX_header header;
        memcpy(&header, file.data(), sizeof(header));
        EXPECT_EQ(header.pixelWidth, header.pixelHeight);
        const ktx_size_t imagesStart = sizeof(header) + header.bytesOfKeyValueData;
        header.numberOfFaces = 6;
        std::vector<ktx_uint8_t> cubeMap(file.begin(), file.begin() + imagesStart);
        memcpy(cubeMap.data(), &header, sizeof(header));
        ktx_size_t pos = imagesStart;
        for (ktx_uint32_t level = 0; level < header.numberOfMipLevels; level++) {
            ktx_uint32_t imageSize;
            memcpy(&imageSize, file.data() + pos, sizeof(imageSize));
            const auto image = file.begin() + pos + sizeof(imageSize);
            cubeMap.insert(cubeMap.end(), file.begin() + pos, image);
            for (int face = 0; face < 6; face++)
                cubeMap.insert(cubeMap.end(), image, image + imageSize);
            pos += sizeof(imageSize) + imageSize;
        }
        EXPECT_EQ(pos, file.size());
        return cubeMap;
    }
};

TEST_F(ktxPrintKTX1InfoTest, PrintsTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    SeekingStream stream(file, file.size());
    testing::internal::CaptureStdout();
    EXPECT_EQ(ktxPrintInfoForMemory(file.data(), file.size()), KTX_SUCCESS);
    EXPECT_EQ(ktxPrintKTX1InfoTextForStream(&stream.stream), KTX_SUCCESS);
    testing::internal::GetCapturedStdout();
}

// The printer allocated bytesOfKeyValueData from the header, up to 4 GiB,
// without checking it against the file.
TEST_F(ktxPrintKTX1InfoTest, KVDLongerThanTheFile) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto file = copyOfFile();
    KTX_header header;
    memcpy(&header, file.data(), sizeof(header));
    ASSERT_NE(header.bytesOfKeyValueData, 0u);
    header.bytesOfKeyValueData = 0xFFFFFFFF;
    memcpy(file.data(), &header, sizeof(header));
    SeekingStream stream(file, file.size());
    testing::internal::CaptureStdout();
    EXPECT_EQ(ktxPrintInfoForMemory(file.data(), file.size()), KTX_FILE_UNEXPECTED_EOF);
    EXPECT_EQ(ktxPrintKTX1InfoTextForStream(&stream.stream), KTX_FILE_UNEXPECTED_EOF);
    testing::internal::GetCapturedStdout();
}

// A file that ends in an image size or image, including the last level,
// must be reported as short while preserving the information already read.
TEST_F(ktxPrintKTX1InfoTest, FileEndsInTheImages) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    expectShortInTheImages(copyOfFile());
}

// For a non-array cube map the printer skips the six faces of each level one
// by one.
TEST_F(ktxPrintKTX1InfoTest, CubeMapEndsInTheImages) {
    ASSERT_TRUE(ktxMemFile != nullptr);
    auto cubeMap = cubeMapOf(copyOfFile());
    SeekingStream stream(cubeMap, cubeMap.size());
    testing::internal::CaptureStdout();
    EXPECT_EQ(ktxPrintInfoForMemory(cubeMap.data(), cubeMap.size()), KTX_SUCCESS);
    EXPECT_EQ(ktxPrintKTX1InfoTextForStream(&stream.stream), KTX_SUCCESS);
    testing::internal::GetCapturedStdout();
    expectShortInTheImages(cubeMap);
}

}  // namespace
>>>>>>> main

/// RAII'fied fs::path wrapper that deletes the file in destructor only if it
/// exists.
class FileRAII {
  public:
    FileRAII() = default;
    FileRAII(fs::path fp) : _fp{fp} {}
    ~FileRAII() {
        if (fs::exists(_fp)) fs::remove(_fp);
    }

    FileRAII& operator=(fs::path other) {
        _fp = other;
        return *this;
    }

    const fs::path& path() { return _fp; }

  private:
    fs::path _fp;
};

template <typename component_type, ktx_uint32_t numComponents, GLenum internalformat>
class ktxTexture2BCnEncodeDecodeTestBase
    : public ktxTexture2TestBase<component_type, numComponents, internalformat> {
  protected:
    using ktxTextureTestBase<component_type, numComponents, internalformat>::helper;
    using ktxTextureTestBase<component_type, numComponents, internalformat>::ktxMemFile;
    using ktxTextureTestBase<component_type, numComponents, internalformat>::ktxMemFileLen;

  public:
    void runTest(ktx_bcn_compression_e bcn, bool rdo) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;

        ktxTexture2* texture = nullptr;
        auto tmpDir = fs::temp_directory_path();

        ASSERT_NE(ktxMemFile, nullptr);
        result = ktxTexture2_CreateFromMemory(ktxMemFile.get(), ktxMemFileLen,
                                              KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &texture);
        texture_raii.reset((ktxTexture*)texture);
        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_NE(texture, nullptr)
            << "ktxTexture_CreateFromMemory failed: " << ktxErrorString(result);
        ASSERT_TRUE(texture->pData != NULL) << "Image data not loaded";

        // Try to catch any test misconfiguration where component_type does not
        // match the set GLFormat/VkFormat (e.g., GLubyte for HDR formats).
        ASSERT_EQ(texture->_protected->_typeSize, sizeof(component_type))
            << "The provided component_type that is used to generate the images "
               "for this texture does not match the type size of the created texture. "
               "E.g., are you setting component_type to GLubyte for an R16G16B16A16_SFLOAT format (or the like)? "
               "This can lead to all sorts of extremely hard to debug issues!";

        VkFormat compressedFormat = VK_FORMAT_UNDEFINED; /* so that gtest stops complaining */
        khr_df_model_e expectedModel = KHR_DF_MODEL_UNSPECIFIED;
        ktx_uint32_t expectedDecompressedFormat = texture->vkFormat;
        bool skip_ktxdiff = false;

        const auto original_tf = ktxTexture2_GetTransferFunction_e(texture);
        const bool is_srgb = original_tf == KHR_DF_TRANSFER_SRGB;

        FileRAII original;
        FileRAII decoded;

        std::string rdo_str = rdo ? "_rdo" : "";
        std::string srgb_str = is_srgb ? "srgb" : "unorm";

        switch (bcn) {
          case KTX_BCN_COMPRESSION_BC1: {
            original = tmpDir / format("encode_rgb8_{}_to_bc1{}_then_decode_original.ktx2", srgb_str, rdo_str);
            decoded = tmpDir / format("encode_rgb8_{}_to_bc1{}_then_decode_decoded.ktx2", srgb_str, rdo_str);
            expectedModel = KHR_DF_MODEL_BC1A;
            if (is_srgb) {
              compressedFormat = VK_FORMAT_BC1_RGB_SRGB_BLOCK;
            } else {
              compressedFormat = VK_FORMAT_BC1_RGB_UNORM_BLOCK;
            }
            break;

          case KTX_BCN_COMPRESSION_BC1A:
          case KTX_BCN_COMPRESSION_BC6HS:
            ASSERT_TRUE(false);
            break;
          }

          case KTX_BCN_COMPRESSION_BC2: {
            original = tmpDir / format("encode_rgba8_{}_to_bc2{}_then_decode_original.ktx2", srgb_str, rdo_str);
            decoded = tmpDir / format("encode_rgba8_{}_to_bc2{}_then_decode_decoded.ktx2", srgb_str, rdo_str);
            expectedModel = KHR_DF_MODEL_BC2;
            if (is_srgb) {
              compressedFormat = VK_FORMAT_BC2_SRGB_BLOCK;
            } else {
              compressedFormat = VK_FORMAT_BC2_UNORM_BLOCK;
            }
            break;
          }

          case KTX_BCN_COMPRESSION_BC3: {
            original = tmpDir / format("encode_rgba8_{}_to_bc3{}_then_decode_original.ktx2", srgb_str, rdo_str);
            decoded = tmpDir / format("encode_rgba8_{}_to_bc3{}_then_decode_decoded.ktx2", srgb_str, rdo_str);
            expectedModel = KHR_DF_MODEL_BC3;
            if (is_srgb) {
              compressedFormat = VK_FORMAT_BC3_SRGB_BLOCK;
            } else {
              compressedFormat = VK_FORMAT_BC3_UNORM_BLOCK;
            }
            break;
          }

          case KTX_BCN_COMPRESSION_BC4: {
            ASSERT_FALSE(is_srgb); // should never occur
            ASSERT_EQ(texture->vkFormat, (ktx_uint32_t)VK_FORMAT_R8_UNORM);
            original = tmpDir / format("encode_r8_unorm_to_bc4{}_then_decode_original.ktx2", rdo_str);
            decoded = tmpDir / format("encode_r8_unorm_to_bc4{}_then_decode_decoded.ktx2", rdo_str);
            compressedFormat = VK_FORMAT_BC4_UNORM_BLOCK;
            expectedModel = KHR_DF_MODEL_BC4;
            break;
          }

          case KTX_BCN_COMPRESSION_BC5: {
            ASSERT_FALSE(is_srgb); // should never occur
            ASSERT_TRUE(texture->vkFormat == VK_FORMAT_R8G8_UNORM ||
                        texture->vkFormat == VK_FORMAT_R8G8_SNORM);
            const auto norm_str = texture->vkFormat == VK_FORMAT_R8G8_UNORM ? "unorm" : "snorm";
            original = tmpDir / format("encode_rg8_{}_to_bc5{}_then_decode_original.ktx2", norm_str, rdo_str);
            decoded = tmpDir / format("encode_rg8_{}_to_bc5{}_then_decode_decoded.ktx2", norm_str, rdo_str);
            expectedModel = KHR_DF_MODEL_BC5;
            if (texture->vkFormat == VK_FORMAT_R8G8_UNORM) {
              compressedFormat = VK_FORMAT_BC5_UNORM_BLOCK;
            } else {
              compressedFormat = VK_FORMAT_BC5_SNORM_BLOCK;
            }
            break;
          }

          case KTX_BCN_COMPRESSION_BC6HU: {
            ASSERT_FALSE(is_srgb);   // should never occur
            ASSERT_FALSE(rdo);      // HDR rdo is not supported (yet)
            compressedFormat = VK_FORMAT_BC6H_UFLOAT_BLOCK;
            expectedModel = KHR_DF_MODEL_BC6H;
            // RGBA16 when encoded decodes into RGB16 (i.e., Alpha is dropped)
            if (texture->vkFormat == VK_FORMAT_R16G16B16A16_SFLOAT) {
                original = tmpDir / "encode_rgba16_sfloat_to_bc6hu_then_decode_original.ktx2";
                decoded = tmpDir / "encode_rgba16_sfloat_to_bc6hu_then_decode_decoded.ktx2";
                expectedDecompressedFormat = VK_FORMAT_R16G16B16_SFLOAT;
                skip_ktxdiff = true;
            } else {
                original = tmpDir / "encode_rgb16_sfloat_to_bc6hu_then_decode_original.ktx2";
                decoded = tmpDir / "encode_rgb16_sfloat_to_bc6hu_then_decode_decoded.ktx2";
            }
            break;
          }

          case KTX_BCN_COMPRESSION_BC7: {
            original = tmpDir / format("encode_rgba8_{}_to_bc7{}_then_decode_original.ktx2", srgb_str, rdo_str);
            decoded = tmpDir / format("encode_rgba8_{}_to_bc7{}_then_decode_decoded.ktx2", srgb_str, rdo_str);
            expectedModel = KHR_DF_MODEL_BC7;
            compressedFormat = is_srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
            break;
          }

          default:  // should never occur
            ASSERT_TRUE(false);
            return;
        }

        result = ktxTexture2_WriteToNamedFile(texture, original.path().string().c_str());
        ASSERT_TRUE(result == KTX_SUCCESS);

        auto depth = texture->baseDepth;
        auto height = texture->baseHeight;
        auto width = texture->baseWidth;
        auto dataSize = texture->dataSize;

        ASSERT_TRUE(depth == 1);

        ktxBCnParams params;
        params.structSize = sizeof(params);
        params.threadCount = 1;
        params.bcn = bcn;
        params.bcnCompressionQuality = KTX_PACK_BCN_QUALITY_LEVEL_MEDIUM;
        params.bcnRDO = rdo;
        result = ktxTexture2_CompressBCnEx(texture, &params);

        ASSERT_EQ(result, KTX_SUCCESS);
        ASSERT_EQ(texture->vkFormat, (ktx_uint32_t)compressedFormat);

        EXPECT_TRUE(ktxTexture2_GetTransferFunction_e(texture) == original_tf);
        khr_df_model_e model = ktxTexture2_GetColorModel_e(texture);
        EXPECT_EQ(model, expectedModel);
        EXPECT_EQ(texture->supercompressionScheme, KTX_SS_NONE);
        EXPECT_TRUE(texture->_private->_supercompressionGlobalData == (ktx_uint8_t*)0);
        EXPECT_EQ(texture->numLevels, helper.numLevels);
        EXPECT_EQ(texture->baseDepth, depth);
        EXPECT_EQ(texture->baseHeight, height);
        EXPECT_EQ(texture->baseWidth, width);
        EXPECT_LT(texture->dataSize, dataSize);

        result = ktxTexture2_DecodeBCn(texture);

        ASSERT_EQ(result, KTX_SUCCESS) << format("ktxTexture2_DecodeBCn failed with error code: {}", ktxErrorString(result));
        EXPECT_EQ(texture->vkFormat, expectedDecompressedFormat);
        model = ktxTexture2_GetColorModel_e(texture);
        EXPECT_EQ(model, KHR_DF_MODEL_RGBSDA);
        EXPECT_EQ(depth, texture->baseDepth);
        EXPECT_EQ(texture->baseHeight, height);
        EXPECT_EQ(texture->baseWidth, width);
        result = ktxTexture2_WriteToNamedFile(texture, decoded.path().string().c_str());

        // ktxdiff cannot be used to compare original RGBA16 with its encoded-then-decoded RGB16 data (i.e.,
        // alpha is dropped) For the moment, just test that the BC6HU encoder works on RGBA16 inputs
        if (skip_ktxdiff) {
            return;
        }

        FileRAII ktxdiffOut = tmpDir / format("ktxdiff_{}_vs_{}.txt", original.path().stem().string(),
                                              decoded.path().stem().string());

        // BC6HU encoder cleans up the SFLOAT16 input by 0'ing negative values
        // We must instruct ktxdiff to ignore comparisons between any negative values (negative vs. 0)
        // otherwise ktxdiff will fail regardless of the set tolerance
        std::string extraKtxdiffArgs;
        if (bcn == KTX_BCN_COMPRESSION_BC6HU)
            extraKtxdiffArgs += " --ignore-signed";

        // Compare orginal vs. decoded texture with 0.08 tolerance
        std::string command =
            format("{} {} {} 0.08 --skip-kvd{} > {}", ktxdiffPath.string(), original.path().string(),
                   decoded.path().string(), extraKtxdiffArgs, ktxdiffOut.path().string());
        int status = std::system(command.c_str());
        EXPECT_EQ(status, 0)
            << format("std::system() with command \"{}\" returned error code: {}", command, status);
        // Copy decoded ktx2 and ktxdiff output files out of tmp directory so that we can inspect it
        if (status != 0) {
          // Print ktxdiff output
          std::cout << std::ifstream(ktxdiffOut.path()).rdbuf();
          {  // Copy original KTX2 file
              std::ifstream src(original.path(), std::ios::binary);
              std::ofstream dst(tmpGeneratedFilesOutputPath / original.path().filename(), std::ios::binary);
              dst << src.rdbuf();
          }
          {  // Copy decoded KTX2 file
              std::ifstream src(decoded.path(), std::ios::binary);
              std::ofstream dst(tmpGeneratedFilesOutputPath / decoded.path().filename(), std::ios::binary);
              dst << src.rdbuf();
          }
          {  // Then copy ktxdiff output text file
              std::ifstream src(ktxdiffOut.path(), std::ios::binary);
              std::ofstream dst(tmpGeneratedFilesOutputPath / ktxdiffOut.path().filename(), std::ios::binary);
              dst << src.rdbuf();
          }
        }
    }
};

// Test fixtures for BCn encode and decode tests.

class ktxTexture2_BCnEncodeDecodeTestR8_UNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 1, GL_R8> {};
class ktxTexture2_BCnEncodeDecodeTestR8_SNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 1, GL_R8_SNORM> {};

class ktxTexture2_BCnEncodeDecodeTestRG8_UNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 2, GL_RG8> {};
class ktxTexture2_BCnEncodeDecodeTestRG8_SNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 2, GL_RG8_SNORM> {};

class ktxTexture2_BCnEncodeDecodeTestRGB8_UNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 3, GL_RGB8> {};
class ktxTexture2_BCnEncodeDecodeTestRGB8_SRGB
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 3, GL_SRGB8> {};

class ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 4, GL_RGBA8> {};
class ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB
    : public ktxTexture2BCnEncodeDecodeTestBase<GLubyte, 4, GL_SRGB8_ALPHA8> {};

// Make sure the component_type is GLushort otherwise you will get UB where
// the tests pass for some file(s) on some machine(s), and "randomly" fail on
// others.
class ktxTexture2_BCnEncodeDecodeTestRGB16_SFLOAT
    : public ktxTexture2BCnEncodeDecodeTestBase<GLushort, 3, GL_RGB16F> {};

class ktxTexture2_BCnEncodeDecodeTestRGBA16_SFLOAT
    : public ktxTexture2BCnEncodeDecodeTestBase<GLushort, 4, GL_RGBA16F> {};

////////////////////////////////////////////
// BCn encode & decode tests
///////////////////////////////////////////

// BC1:
//    - VK_FORMAT_R8G8B8_UNORM
//    - VK_FORMAT_R8G8B8_SRGB
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGB8_UNORM, encode_rgb8_unorm_to_bc1_then_decode) { runTest(KTX_BCN_COMPRESSION_BC1, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGB8_UNORM, encode_rgb8_unorm_to_bc1_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC1, true); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGB8_SRGB, encode_rgb8_srgb_to_bc1_then_decode) { runTest(KTX_BCN_COMPRESSION_BC1, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGB8_SRGB, encode_rgb8_srgb_to_bc1_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC1, true); }

// BC2:
//    - VK_FORMAT_R8G8B8A8_UNORM
//    - VK_FORMAT_R8G8B8A8_SRGB
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc2_then_decode) { runTest(KTX_BCN_COMPRESSION_BC2, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc2_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC2, true); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc2_then_decode) { runTest(KTX_BCN_COMPRESSION_BC2, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc2_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC2, true); }

// BC3:
//    - VK_FORMAT_R8G8B8_UNORM
//    - VK_FORMAT_R8G8B8_SRGB
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc3_then_decode) { runTest(KTX_BCN_COMPRESSION_BC3, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc3_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC3, true); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc3_then_decode) { runTest(KTX_BCN_COMPRESSION_BC3, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc3_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC3, true); }

// BC4:
//    - VK_FORMAT_R8_UNORM
TEST_F(ktxTexture2_BCnEncodeDecodeTestR8_UNORM, encode_r8_unorm_to_bc4_then_decode) { runTest(KTX_BCN_COMPRESSION_BC4, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestR8_UNORM, encode_r8_unorm_to_bc4_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC4, true); }

// BC5:
//    - VK_FORMAT_R8G8_UNORM
TEST_F(ktxTexture2_BCnEncodeDecodeTestRG8_UNORM, encode_rg8_unorm_to_bc5_then_decode) { runTest(KTX_BCN_COMPRESSION_BC5, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRG8_UNORM, encode_rg8_unorm_to_bc5_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC5, true); }

// BC6HU:
//    - VK_FORMAT_R16G16B16_SFLOAT
//    - VK_FORMAT_R16G16B16A16_SFLOAT
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGB16_SFLOAT, encode_rgb16_sfloat_to_bc6hu_then_decode) { runTest(KTX_BCN_COMPRESSION_BC6HU, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA16_SFLOAT, encode_rgba16_sfloat_to_bc6hu_then_decode) { runTest(KTX_BCN_COMPRESSION_BC6HU, false); }

// TODO: add BC6HS encode-then-decode test once a BC6HS encoder is implemented (if it is at all planned)
// BC6HS:
//    - VK_FORMAT_R16G16B16A16_SFLOAT
// TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA16_SFLOAT, encode_rgba16_sfloat_to_bc6hs_then_decode) { runTest(KTX_BCN_COMPRESSION_BC6HS); }

// BC7:
//    - VK_FORMAT_R8G8B8A8_UNORM
//    - VK_FORMAT_R8G8B8A8_SRGB
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc7_then_decode) { runTest(KTX_BCN_COMPRESSION_BC7, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_UNORM, encode_rgba8_unorm_to_bc7_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC7, true); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc7_then_decode) { runTest(KTX_BCN_COMPRESSION_BC7, false); }
TEST_F(ktxTexture2_BCnEncodeDecodeTestRGBA8_SRGB, encode_rgba8_srgb_to_bc7_rdo_then_decode) { runTest(KTX_BCN_COMPRESSION_BC7, true); }

//-------------------------------------------------
// Template for base fixture for BCn decode tests.
//-------------------------------------------------

class ktxTexture2BCnDecodeTestBase : public ::testing::Test {
  public:
    void runTest(const std::u8string& bcnFileName, const std::u8string bcnOriginal) {
        ktxTexture_unique_ptr texture_raii{nullptr, ktxTexture_Deleter};
        KTX_error_code result;
        ktxTexture2* texture = nullptr;
        ktx_uint32_t expectedDecompressedFormat;
        fs::path bcnPath = ktx2Path;
        bcnPath.replace_filename(bcnFileName);
        auto tmpDir = fs::temp_directory_path();

        result = ktxTexture2_CreateFromNamedFile(
            reinterpret_cast<const char*>(bcnPath.u8string().c_str()),
            KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &texture);
        texture_raii.reset((ktxTexture*)texture);

        EXPECT_EQ(result, KTX_SUCCESS);
        ASSERT_NE(texture, nullptr)
            << format("ktxTexture2_CreateFromNamedFile \"{}\" failed: {}",
                      from_u8string(bcnPath.u8string()), ktxErrorString(result));

        khr_df_model_e colormodel = ktxTexture2_GetColorModel_e(texture);
        ASSERT_TRUE(colormodel == KHR_DF_MODEL_BC1A || colormodel == KHR_DF_MODEL_BC2 ||
                    colormodel == KHR_DF_MODEL_BC3 || colormodel == KHR_DF_MODEL_BC4 ||
                    colormodel == KHR_DF_MODEL_BC5 || colormodel == KHR_DF_MODEL_BC6H ||
                    colormodel == KHR_DF_MODEL_BC7)
            << format("Color model of \"{}\" {} is not a BCn encoded ktx test file",
                      from_u8string(bcnPath.u8string()), dfdToStringColorModel(colormodel));

        switch (texture->vkFormat) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8B8_UNORM;
            break;

        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8B8A8_UNORM;
            break;

        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8B8_SRGB;
            break;

        case VK_FORMAT_BC3_SRGB_BLOCK:
        case VK_FORMAT_BC2_SRGB_BLOCK:
        case VK_FORMAT_BC7_SRGB_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8B8A8_SRGB;
            break;

        case VK_FORMAT_BC4_UNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8_UNORM;
            break;

        case VK_FORMAT_BC4_SNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8_SNORM;
            break;

        case VK_FORMAT_BC5_UNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8_UNORM;
            break;

        case VK_FORMAT_BC5_SNORM_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R8G8_SNORM;
            break;

        case VK_FORMAT_BC6H_UFLOAT_BLOCK:
        case VK_FORMAT_BC6H_SFLOAT_BLOCK:
            expectedDecompressedFormat = VK_FORMAT_R16G16B16_SFLOAT;
            break;

        default:
            ASSERT_TRUE(false) << format(
                "VkFormat {} is not of a supported BCn block compression format.",
                texture->vkFormat);
            break;  // should never occur because of colormodel check above
        }

        ASSERT_TRUE(texture->isCompressed);
        ASSERT_FALSE(ktxTexture2_NeedsTranscoding(texture));
        ASSERT_TRUE(texture->pDfd != nullptr);

        auto height = texture->baseHeight;
        auto width = texture->baseWidth;
        auto depth = texture->baseDepth;
        ASSERT_TRUE(depth == 1);
        auto numLayers = texture->numLayers;
        auto isArray = texture->isArray;
        auto isHdr = ktxTexture2_IsHDR(texture);
        auto isPremultipliedAlpha = ktxTexture2_GetPremultipliedAlpha(texture);

        result = ktxTexture2_DecodeBCn(texture);

        ASSERT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture2_DecodeBCn failed: {}", ktxErrorString(result));
        // Get the pointer to the updated DFD
        ASSERT_FALSE(ktxTexture2_NeedsTranscoding(texture));
        ASSERT_FALSE(texture->isCompressed);
        ASSERT_TRUE(texture->pDfd != nullptr);
        uint32_t* pBdb = texture->pDfd + 1;
        EXPECT_EQ(texture->vkFormat, expectedDecompressedFormat);
        khr_df_model_e model = static_cast<khr_df_model_e>(KHR_DFDVAL(pBdb, MODEL));
        EXPECT_EQ(model, KHR_DF_MODEL_RGBSDA);
        EXPECT_EQ(height, texture->baseHeight);
        EXPECT_EQ(width, texture->baseWidth);
        EXPECT_EQ(depth, texture->baseDepth);
        EXPECT_EQ(numLayers, texture->numLayers);
        EXPECT_EQ(isArray, texture->isArray);
        EXPECT_EQ(isHdr, ktxTexture2_IsHDR(texture));
        EXPECT_EQ(isPremultipliedAlpha, ktxTexture2_GetPremultipliedAlpha(texture));

        FileRAII decodedPath = tmpDir / ("decoded_" + from_u8string(bcnFileName));
        result = ktxTexture2_WriteToNamedFile(texture, decodedPath.path().string().c_str());
        ASSERT_EQ(result, KTX_SUCCESS)
            << format("ktxTexture2_WriteToNamedFile failed: {}", ktxErrorString(result));

        // Compare orginal vs. decoded texture with 0.08 tolerance
        fs::path bcnOriginalPath = ktx2Path;
        bcnOriginalPath.replace_filename(bcnOriginal);
        FileRAII ktxdiffOut =
            tmpDir / format("ktxdiff_{}_vs_{}.txt", bcnOriginalPath.stem().string(),
                            decodedPath.path().stem().string());
        std::string command =
            format("{} {} {} 0.08 --skip-kvd > {}", ktxdiffPath.string(),
                   bcnOriginalPath.string(), decodedPath.path().string(), ktxdiffOut.path().string());
        int status = std::system(command.c_str());
        EXPECT_EQ(status, 0) << format(
            "std::system() with command \"{}\" returned error code: {}", command, status);
        // Copy decoded ktx2 and ktxdiff output files out of tmp directory so that we can
        // inspect it
        if (status != 0) {
            // Print ktxdiff output
            std::cout << std::ifstream(ktxdiffOut.path()).rdbuf();
            {  // Copy decoded KTX2 file
                std::ifstream src(decodedPath.path(), std::ios::binary);
                std::ofstream dst(tmpGeneratedFilesOutputPath / decodedPath.path().filename(),
                                  std::ios::binary);
                dst << src.rdbuf();
            }
            {  // Then copy ktxdiff output text file if it exists
                std::ifstream src(ktxdiffOut.path(), std::ios::binary);
                std::ofstream dst(tmpGeneratedFilesOutputPath / ktxdiffOut.path().filename(),
                                  std::ios::binary);
                dst << src.rdbuf();
            }
        }
    }
};

// Test fixtures for BCn decode tests.

////////////////////////////////////////////
// BCn decode tests
///////////////////////////////////////////

// BC1:
//    - VK_FORMAT_R8G8B8_UNORM
//    - VK_FORMAT_R8G8B8_SRGB
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgb8_unorm_bc1) { runTest(u8"rgb8_unorm_bc1.ktx2", u8"rgb8_unorm_input_for_bc1.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgb8_srgb_bc1) { runTest(u8"rgb8_srgb_bc1.ktx2", u8"rgb8_srgb_input_for_bc1.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgb8_srgb_bc1_rdo_zlib) { runTest(u8"rgb8_srgb_bc1_rdo_zlib.ktx2", u8"rgb8_srgb_input_for_bc1.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgb8_srgb_bc1_rdo_zstd) { runTest(u8"rgb8_srgb_bc1_rdo_zstd.ktx2", u8"rgb8_srgb_input_for_bc1.ktx2"); }

// BC2:
//  - VK_FORMAT_R8G8B8A8_UNORM
//  - VK_FORMAT_R8G8B8A8_SRGB (TODO)
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_unorm_bc2) { runTest(u8"rgba8_unorm_bc2.ktx2", u8"rgba8_unorm_input_for_bc2.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc2) { runTest(u8"rgba8_srgb_bc2.ktx2", u8"rgba8_srgb_input_for_bc2.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc2_rdo_zlib) { runTest(u8"rgba8_srgb_bc2_rdo_zlib.ktx2", u8"rgba8_srgb_input_for_bc2.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc2_rdo_zstd) { runTest(u8"rgba8_srgb_bc2_rdo_zstd.ktx2", u8"rgba8_srgb_input_for_bc2.ktx2"); }

// BC3:
//    - VK_FORMAT_R8G8B8_UNORM
//    - VK_FORMAT_R8G8B8_SRGB
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_unorm_bc3) { runTest(u8"rgba8_unorm_bc3.ktx2", u8"rgba8_unorm_input_for_bc3.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc3) { runTest(u8"rgba8_srgb_bc3.ktx2", u8"rgba8_srgb_input_for_bc3.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc3_rdo_zlib) { runTest(u8"rgba8_srgb_bc3_rdo_zlib.ktx2", u8"rgba8_srgb_input_for_bc3.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc3_rdo_zstd) { runTest(u8"rgba8_srgb_bc3_rdo_zstd.ktx2", u8"rgba8_srgb_input_for_bc3.ktx2"); }

// BC4:
//    - VK_FORMAT_R8_UNORM
TEST_F(ktxTexture2BCnDecodeTestBase, decode_r8_unorm_bc4) { runTest(u8"r8_unorm_bc4.ktx2", u8"r8_unorm_input_for_bc4.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_r8_unorm_bc4_rdo_zlib) { runTest(u8"r8_unorm_bc4_rdo_zlib.ktx2", u8"r8_unorm_input_for_bc4.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_r8_unorm_bc4_rdo_zstd) { runTest(u8"r8_unorm_bc4_rdo_zstd.ktx2", u8"r8_unorm_input_for_bc4.ktx2"); }

// BC5:
//    - VK_FORMAT_R8G8_UNORM
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rg8_unorm_bc5) { runTest(u8"rg8_unorm_bc5.ktx2", u8"rg8_unorm_input_for_bc5.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rg8_unorm_bc5_rdo_zlib) { runTest(u8"rg8_unorm_bc5_rdo_zlib.ktx2", u8"rg8_unorm_input_for_bc5.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rg8_unorm_bc5_rdo_zstd) { runTest(u8"rg8_unorm_bc5_rdo_zstd.ktx2", u8"rg8_unorm_input_for_bc5.ktx2"); }

// BC6HU:
//    - VK_FORMAT_R16G16B16_SFLOAT
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgb16_sfloat_bc6hu) { runTest(u8"rgb16_sfloat_bc6hu.ktx2", u8"rgb16_sfloat_input_for_bc6hu.ktx2"); }
// RDO is not supported for HDR formats

// TODO: add BC6HS decode test once a BC6HS encoder is implemented (if it is at all planned)
// BC6HS:
//    - VK_FORMAT_R16G16B16A16_SFLOAT
// TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba16_sfloat_bc6hs) {
// runTest(u8"rgba16_sfloat_bc6hs.ktx2"); }

// BC7:
//    - VK_FORMAT_R8G8B8A8_UNORM
//    - VK_FORMAT_R8G8B8A8_SRGB
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_unorm_bc7) { runTest(u8"rgba8_unorm_bc7.ktx2", u8"rgba8_unorm_input_for_bc7.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc7) { runTest(u8"rgba8_srgb_bc7.ktx2", u8"rgba8_srgb_input_for_bc7.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc7_rdo_zlib) { runTest(u8"rgba8_srgb_bc7_rdo_zlib.ktx2", u8"rgba8_srgb_input_for_bc7.ktx2"); }
TEST_F(ktxTexture2BCnDecodeTestBase, decode_rgba8_srgb_bc7_rdo_zstd) { runTest(u8"rgba8_srgb_bc7_rdo_zstd.ktx2", u8"rgba8_srgb_input_for_bc7.ktx2"); }

}  // namespace

int main(int argc, char* argv[]) {
    testing::InitGoogleTest(&argc, argv);

    if (!::testing::FLAGS_gtest_list_tests) {
        if (argc != 4) {
            std::cerr << "Usage: " << argv[0] << " <test resources path> <ktxdiff path> <generated-files-output path>\n";
            return -1;
        }

        fs::path resourcesPath;
        std::vector<std::u8string> u8argv;
        InitUTF8CLI(argc, argv, u8argv);
        resourcesPath = u8argv[1];
        resourcesPath /= "";  // Ensure trailing / so path is handled as directory.
        ktxdiffPath = u8argv[2];
        tmpGeneratedFilesOutputPath = u8argv[3];
        if (!std::filesystem::exists(tmpGeneratedFilesOutputPath))
            std::filesystem::create_directories(tmpGeneratedFilesOutputPath);

        std::error_code ec;
        auto stat = fs::status(resourcesPath, ec);
        if (!fs::exists(stat)) {
            std::cerr << format("{} does not exist.\n",
                                     from_u8string(resourcesPath.u8string()));
            return -2;
        } else if (!std::filesystem::is_directory(stat)) {
            std::cerr << format("{} is not a directory.\n",
                                     from_u8string(resourcesPath.u8string()));
            return -3;
        }
        unicodePath = resourcesPath / u8"unicode" / "";
        ktx2Path = resourcesPath / u8"ktx2" / "";

#if defined(_WIN32)
        ktxdiffPath.replace_extension("exe");
#endif
        // std::system on Windows fails to find the command if "/" is used.
        ktxdiffPath.make_preferred();
        stat = fs::status(ktxdiffPath, ec);
        if (!fs::exists(stat)) {
            std::cerr << format("{} does not exist.\n",
                                     from_u8string(ktxdiffPath.u8string()));
            return -4;
        } else if (std::filesystem::is_directory(stat)) {
            std::cerr << format("{} is a directory.\n",
                                     from_u8string(ktxdiffPath.u8string()));
            return -3;
        }
    }

    return RUN_ALL_TESTS();
}
