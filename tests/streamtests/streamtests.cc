// Copyright 2021 Paolo Jovon, All Rights Reserved.
// SPDX-License-Identifier: Apache-2.0

#include <version>
#include <cstring>
#include <sys/types.h>
#include <sys/stat.h>
#include <algorithm>
#include <filesystem>
#if defined(__cpp_lib_format)
  #include <format>
#else
  // Sigh!! gcc11 does not support std::format though it has a g++20 option.
  // Use {fmt} instead.
  #include <fmt/ostream.h>
#endif
#include <memory>
#include <utility>
#include <vector>
#include <iostream>
#include <fstream>
#include <sstream>
#include "ktx.h"
#include "gtest/gtest.h"
#include "platform_utils.h"
#include "sbufstream.h"

namespace
{

constexpr const char8_t SAMPLE_KTX1[] = u8"pattern_02_bc2.ktx";
constexpr const char8_t SAMPLE_KTX2[] = u8"pattern_02_bc2.ktx2";

namespace fs = std::filesystem;
fs::path ktxPath;
fs::path ktx2Path;

namespace fs = std::filesystem;
#if defined(__cpp_lib_format)
  using namespace std;
#else
  using namespace fmt;
#endif

std::unique_ptr<std::streambuf> testImageFilebuf(fs::path& path, const std::u8string& name)
{
    fs::path imagePath;
    imagePath = path / name;
    
    auto filebuf = std::make_unique<std::filebuf>();
    filebuf->open(imagePath, std::ios::in | std::ios::binary);
    if (filebuf->is_open())
    {
        return filebuf;
    }
    return nullptr;
}

/// A ktxStream that wraps a C++ std::streambuf.
class ktxStreamTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        _ktx1Streambuf = testImageFilebuf(ktxPath, SAMPLE_KTX1);
        ASSERT_TRUE(_ktx1Streambuf) << "Could not load sample KTX1";

        _ktx2Streambuf = testImageFilebuf(ktx2Path, SAMPLE_KTX2);
        ASSERT_TRUE(_ktx2Streambuf) << "Could not load sample KTX2";
    }

    void TearDown() override
    {
        _ktx1Streambuf.reset();
        _ktx2Streambuf.reset();
    }

    std::unique_ptr<std::streambuf> _ktx1Streambuf;
    std::unique_ptr<std::streambuf> _ktx2Streambuf;
};

/// A RAIIfied ktxTexture.
template <typename T>
class KtxTexture final
{
public:
    KtxTexture(std::nullptr_t null = nullptr)
        : _handle{nullptr}
    {
        (void)null;
    }

    KtxTexture(T* handle)
        : _handle{handle}
    {
    }

    KtxTexture(const KtxTexture&) = delete;
    KtxTexture &operator=(const KtxTexture&) = delete;

    KtxTexture(KtxTexture&& toMove)
        : _handle{toMove._handle}
    {
        toMove._handle = nullptr;
    }

    KtxTexture &operator=(KtxTexture&& toMove)
    {
        _handle = toMove._handle;
        toMove._handle = nullptr;
        return *this;
    }

    ~KtxTexture()
    {
        if (_handle)
        {
            ktxTexture_Destroy(handle<ktxTexture>()); _handle = nullptr;
        }
    }

    template <typename U = T>
    inline U* handle() const
    {
        return reinterpret_cast<U*>(_handle);
    }

    template <typename U = T>
    inline U** pHandle()
    {
        return reinterpret_cast<U**>(&_handle);
    }

    inline operator T*() const
    {
        return _handle;
    }

private:
    T* _handle;
};

/// Expects two textures to be equal in content (but not necessarily be the same texture).
bool expectSameTextureContent(const ktxTexture* tex1, const ktxTexture* tex2)
{
    bool ok = true;
#define EXPECT_EQ_OK(val1, val2) \
    ok = ok && (val1) == (val2); \
    EXPECT_EQ(val1, val2)

    EXPECT_EQ_OK(tex1->classId, tex2->classId) << "Mismatched texture type (KTX1 or KTX2)";

    EXPECT_EQ_OK(tex1->isArray, tex2->isArray) << "Both textures should [not] be array textures";
    EXPECT_EQ_OK(tex1->isCubemap, tex2->isCubemap) << "Both textures should [not] be cubemap [arrays]";
    EXPECT_EQ_OK(tex1->isCompressed, tex2->isCompressed) << "Both textures should [not] be compressed";

    EXPECT_EQ_OK(tex1->baseWidth, tex2->baseWidth) << "Mismatched base width";
    EXPECT_EQ_OK(tex1->baseHeight, tex2->baseHeight) << "Mismatched base height";
    EXPECT_EQ_OK(tex1->baseDepth, tex2->baseDepth) << "Mismatched base depth";
    EXPECT_EQ_OK(tex1->numDimensions, tex2->numDimensions) << "Mismatched # of texture dimensions";
    EXPECT_EQ_OK(tex1->numLevels, tex2->numLevels) << "Mismatched # of texture levels";
    EXPECT_EQ_OK(tex1->numLayers, tex2->numLayers) << "Mismatched # of texture layers";
    EXPECT_EQ_OK(tex1->numFaces, tex2->numFaces) << "Mismatched # of texture faces";

    EXPECT_EQ_OK(tex1->orientation.x, tex2->orientation.x) << "Mismatched X orientation";
    EXPECT_EQ_OK(tex1->orientation.y, tex2->orientation.y) << "Mismatched Y orientation";
    EXPECT_EQ_OK(tex1->orientation.z, tex2->orientation.z) << "Mismatched Z orientation";

    EXPECT_EQ_OK(tex1->kvDataLen, tex2->kvDataLen) << "Mismatched K/V data length";
    auto* e1 = ktxHashList_Next(tex1->kvDataHead);
    auto* e2 = ktxHashList_Next(tex2->kvDataHead);
    for(size_t i = 0; e1 && e2; e1 = ktxHashList_Next(e1), e2 = ktxHashList_Next(e2), i++)
    {
        unsigned int len1 = 0, len2 = 0;
        {
            char *key1 = nullptr, *key2 = nullptr;
            (void)ktxHashListEntry_GetKey(e1, &len1, &key1);
            (void)ktxHashListEntry_GetKey(e2, &len2, &key2);
            EXPECT_EQ_OK(strncmp(key1, key2, std::min(len1, len2)), 0) << i << "th key mismatch";
        }
        {
            void *val1 = nullptr, *val2 = nullptr;
            (void)ktxHashListEntry_GetValue(e1, &len1, &val1);
            (void)ktxHashListEntry_GetValue(e2, &len2, &val2);
            EXPECT_EQ_OK(memcmp(val1, val2, std::min(len1, len2)), 0) << i << "th value mismatch";
        }
    }

    EXPECT_EQ_OK(tex1->dataSize, tex2->dataSize) << "Mismatched image data size";
    EXPECT_EQ_OK(memcmp(tex1->pData, tex2->pData, std::min(tex1->dataSize, tex2->dataSize)), 0) << "Mismatched image data";

#undef EXPECT_EQ_OK
    return ok;
}

// Derived `StreambufStream` so that we can track if `destruct()` is called on
// the ktxStream copied by `ktxTexture?_CreateFromStream()` when it is supplied
// with `KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT` flag.
template <typename T>
class StreambufStreamTest : public StreambufStream<T> {
  public:
    StreambufStreamTest(T streambuf, std::ios::openmode seek_mode = std::ios::in | std::ios::out)
        : StreambufStream<T>(std::move(streambuf), seek_mode) {
        this->_stream->destruct = destruct;
    }

    inline bool destructed() { return _destructed; }

  protected:
    static void destruct(ktxStream* str) {
        auto self = (StreambufStreamTest*)StreambufStream<T>::parent(str);
        self->_destructed = true;
    }

    bool _destructed = false;
};

// --- Tests ---

/// Test any memory issues (mainly through ASan) that might occur when ktxTexture?
/// outlives the ktxStream owner StreambufStream. This mainly tests that
/// ~StreambufStream() is well implemented.
TEST_F(ktxStreamTest, KtxTextureOutlivesStreambufStreamCase0)
{
    KtxTexture<ktxTexture2> texture2;
    {
        // ktxTexture2_CreateFromStream with KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT will destroy
        // the stream when it finishes loading the data. Thus this tests that no issues occur when the
        // StreambufStream outlives its underlying ktxStream.
        StreambufStream ktx2Stream{std::move(_ktx2Streambuf), std::ios::in};
        ktxTexture2_CreateFromStream(ktx2Stream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, texture2.pHandle());
    }
}  // ktxTexture? should NOT call ktxStream->destruct() again because it will cause invalid memory access

/// This section below is disabled because it illustrates an incorrect usage of
/// ktxStream. If you create an object (say 'ktxTexture2') that still needs
/// to access data owned by another object (say 'StreambufStream') then it is
/// your responsibility to guarantee that the dependency at least outlives (>=)
/// the dependent.
#if 0
TEST_F(ktxStreamTest, KtxTextureOutlivesStreambufStreamCase1) {
    KtxTexture<ktxTexture2> texture2;
    {
        // ktxTexture2 outlives StreambufStream but doesn't call
        // ktxStream->destruct() because of the supplied
        // KTX_TEXTURE_CREATE_NO_FLAGS.
        StreambufStream srcStream{std::move(_ktx2Streambuf), std::ios::in};
        ktxTexture2_CreateFromStream(srcStream.stream(), KTX_TEXTURE_CREATE_NO_FLAGS,
                                     texture2.pHandle());
        // ktxStream copy created by ktxTexture?_CreateFromStream should be
        // destroyed otherwise you get all sorts of issues. StreambufStream
        // simply cannot guarantee this.
    }  // The original ktxStream (alongside the data it owns/points to) is destroyed.
       // ktxTexture2 will still call ktxStream->destruct() (on its copy of ktxStream struct)
       // which will cause all sorts of memory issues.
}  // ktxTexture? should NOT call destruct because the original ktxStream went out of scope
#endif

TEST_F(ktxStreamTest, CanCreateKtx1FromCppStream)
{
    StreambufStreamTest ktx1Stream{std::move(_ktx1Streambuf), std::ios::in};
    KtxTexture<ktxTexture1> texture1;

    KTX_error_code err = ktxTexture1_CreateFromStream(ktx1Stream.stream(),
                                                      KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                      texture1.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create KTX1 from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture1, nullptr) << "Newly-created KTX1 is null";
    EXPECT_TRUE(ktx1Stream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
}

TEST_F(ktxStreamTest, CanCreateKtx2FromCppStream)
{
    StreambufStreamTest ktx2Stream{std::move(_ktx2Streambuf), std::ios::in};
    KtxTexture<ktxTexture2> texture2;

    KTX_error_code err = ktxTexture2_CreateFromStream(ktx2Stream.stream(),
                                                      KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                      texture2.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create KTX1 from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture2, nullptr) << "Newly-created KTX1 is null";
    EXPECT_TRUE(ktx2Stream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
}

TEST_F(ktxStreamTest, CanCreateAutoKtxFromCppStream)
{
    StreambufStreamTest ktxStream{std::move(_ktx2Streambuf), std::ios::in}; // Or could use the KTX1, no difference
    KtxTexture<ktxTexture> texture;

    KTX_error_code err = ktxTexture_CreateFromStream(ktxStream.stream(),
                                                     KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                     texture.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create auto-detected KTX from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture, nullptr) << "Newly-created auto-detected KTX is null";
    EXPECT_TRUE(ktxStream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
}

// A stream with only the 12-byte file identifier, shorter than the header of
// either KTX 1 or KTX 2. Creating a texture from it must fail, and the stream
// must be destructed as on every other failure, or the stream a
// ktxTexture?_CreateFrom* function constructs itself leaks.
static std::unique_ptr<std::streambuf> identifierOnly(std::streambuf& file)
{
    std::string identifier(12, '\0');
    EXPECT_EQ(file.sgetn(identifier.data(), 12), 12);
    return std::make_unique<std::stringbuf>(identifier, std::ios::in);
}

TEST_F(ktxStreamTest, DestructsKtx1StreamShorterThanHeader)
{
    StreambufStreamTest ktx1Stream{identifierOnly(*_ktx1Streambuf), std::ios::in};
    KtxTexture<ktxTexture1> texture1;

    KTX_error_code err = ktxTexture1_CreateFromStream(ktx1Stream.stream(),
                                                      KTX_TEXTURE_CREATE_NO_FLAGS,
                                                      texture1.pHandle());
    EXPECT_EQ(err, KTX_FILE_UNEXPECTED_EOF) << ktxErrorString(err);
    EXPECT_EQ(texture1.handle(), nullptr);
    EXPECT_TRUE(ktx1Stream.destructed()) << "ktxStream should have been destructed";
}

TEST_F(ktxStreamTest, DestructsKtx2StreamShorterThanHeader)
{
    StreambufStreamTest ktx2Stream{identifierOnly(*_ktx2Streambuf), std::ios::in};
    KtxTexture<ktxTexture2> texture2;

    KTX_error_code err = ktxTexture2_CreateFromStream(ktx2Stream.stream(),
                                                      KTX_TEXTURE_CREATE_NO_FLAGS,
                                                      texture2.pHandle());
    EXPECT_EQ(err, KTX_FILE_UNEXPECTED_EOF) << ktxErrorString(err);
    EXPECT_EQ(texture2.handle(), nullptr);
    EXPECT_TRUE(ktx2Stream.destructed()) << "ktxStream should have been destructed";
}

// As the source is the streambuf from a reading a disk file, these tests of std::cin are
// unable to test for correct handling when seeking is not possible. Looking for ideas
// on how to test that within gtest.
TEST_F(ktxStreamTest, CanCreateKtx1FromStdCin)
{
    // Save cin's read buffer
    std::streambuf* real_cin_sbuf = std::cin.rdbuf();
    // Open input file and get its streambuf.
    std::unique_ptr<std::streambuf> filebuf = testImageFilebuf(ktxPath, SAMPLE_KTX1);
    // Redirect cin to read from filebuf.
    std::cin.rdbuf(filebuf.get());

    StreambufStreamTest ktx1Stream{std::cin.rdbuf(), std::ios::in};
    KtxTexture<ktxTexture1> texture1;

    KTX_error_code err = ktxTexture1_CreateFromStream(ktx1Stream.stream(),
                                                      KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                      texture1.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create KTX2 from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture1, nullptr) << "Newly-created KTX2 is null";
    EXPECT_TRUE(ktx1Stream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";

    // cout to its old self
    std::cin.rdbuf(real_cin_sbuf);
}

TEST_F(ktxStreamTest, CanCreateKtx2FromStdCin)
{
    // Save cin's read buffer
    std::streambuf* real_cin_sbuf = std::cin.rdbuf();
    // Open input file and get its streambuf.
    std::unique_ptr<std::streambuf> filebuf = testImageFilebuf(ktx2Path, SAMPLE_KTX2);
    // Redirect cin to read from filebuf.
    std::cin.rdbuf(filebuf.get());

    StreambufStreamTest ktx2Stream{std::cin.rdbuf(), std::ios::in};
    KtxTexture<ktxTexture2> texture2;

    KTX_error_code err = ktxTexture2_CreateFromStream(ktx2Stream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, texture2.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create KTX2 from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture2, nullptr) << "Newly-created KTX2 is null";
    EXPECT_TRUE(ktx2Stream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";

    // cout to its old self
    std::cin.rdbuf(real_cin_sbuf);
}

TEST_F(ktxStreamTest, CanCreateAutoFromStdCin)
{
    // Save cin's read buffer
    std::streambuf* real_cin_sbuf = std::cin.rdbuf();
    // Open input file and get its streambuf.
    std::unique_ptr<std::streambuf> filebuf = testImageFilebuf(ktx2Path, SAMPLE_KTX2);
    // Redirect cin to read from filebuf.
    std::cin.rdbuf(filebuf.get());

    StreambufStreamTest ktxStream{std::cin.rdbuf(), std::ios::in};
    KtxTexture<ktxTexture> texture;

    KTX_error_code err = ktxTexture_CreateFromStream(ktxStream.stream(),
                                                     KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT,
                                                     texture.pHandle());
    EXPECT_EQ(err, KTX_SUCCESS) << "Failed to create KTX2 from C++ stream: " << ktxErrorString(err);
    ASSERT_NE(texture, nullptr) << "Newly-created KTX2 is null";
    EXPECT_TRUE(ktxStream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";

    // cout to its old self
    std::cin.rdbuf(real_cin_sbuf);
}

TEST_F(ktxStreamTest, CanWriteKtx1AsKtx2ToCppStream)
{
    KTX_error_code err{KTX_INVALID_VALUE};
    auto dstStreambuf = std::make_unique<std::stringbuf>();

    StreambufStreamTest srcStream{std::move(_ktx1Streambuf), std::ios::in};
    StreambufStreamTest dstStream{std::move(dstStreambuf)};

    KtxTexture<ktxTexture1> srcTexture1{nullptr};
    KtxTexture<ktxTexture2> dstTexture2{nullptr};

    {
        std::cerr << "Loading KTX1 from file" << std::endl;

        err = ktxTexture1_CreateFromStream(srcStream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, srcTexture1.pHandle());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to load source KTX1 from C++ stream: " << ktxErrorString(err);
        ASSERT_NE(srcTexture1, nullptr) << "Source KTX1 is null";
        EXPECT_TRUE(srcStream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
    }
    {
        std::cerr << "Converting KTX1 -> KTX2" << std::endl;

        // We're about to write to `dstStream`
        dstStream.seek_mode(std::ios::out);

        err = ktxTexture1_WriteKTX2ToStream(srcTexture1, dstStream.stream());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to convert KTX1 -> KTX2 to C++ stream: " << ktxErrorString(err);
    }
    {
        std::cerr << "Loading the converted KTX2" << std::endl;

        // Rewind dstStream and set it up for reading
        dstStream.streambuf()->pubseekpos(0, std::ios::in);
        dstStream.seek_mode(std::ios::in);

        err = ktxTexture2_CreateFromStream(dstStream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, dstTexture2.pHandle());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to load converted KTX2 from C++ stream: " << ktxErrorString(err);
        ASSERT_NE(dstTexture2, nullptr) << "Destination KTX2 is null";
        EXPECT_TRUE(dstStream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
    }
}

TEST_F(ktxStreamTest, CanWriteKtx2ToCppStream)
{
    KTX_error_code err{KTX_INVALID_VALUE};
    auto dstStreambuf = std::make_unique<std::stringbuf>();

    StreambufStreamTest srcStream{std::move(_ktx2Streambuf), std::ios::in};
    StreambufStreamTest dstStream{std::move(dstStreambuf)};

    KtxTexture<ktxTexture2> srcTexture2;
    KtxTexture<ktxTexture2> dstTexture2;

    {
        std::cerr << "Loading KTX2 from file" << std::endl;

        err = ktxTexture2_CreateFromStream(srcStream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, srcTexture2.pHandle());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to load source KTX2 from C++ stream: " << ktxErrorString(err);
        ASSERT_NE(srcTexture2, nullptr) << "Source KTX2 is null";
        EXPECT_TRUE(srcStream.destructed()) << "ktxStream should have been destructed (LOAD_IMAGE_DATA_BIT set)";
    }
    {
        std::cerr << "Writing KTX2 -> copied KTX2" << std::endl;

        // We're about to write to `dstStream`
        dstStream.seek_mode(std::ios::out);

        err = ktxTexture_WriteToStream(srcTexture2.handle<ktxTexture>(), dstStream.stream());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to convert KTX1 -> KTX2 to C++ stream: " << ktxErrorString(err);
    }
    {
        std::cerr << "Loading the converted KTX2" << std::endl;

        // Rewind dstStream and set it up for reading
        dstStream.streambuf()->pubseekpos(0, std::ios::in);
        dstStream.seek_mode(std::ios::in);

        err = ktxTexture2_CreateFromStream(dstStream.stream(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, dstTexture2.pHandle());
        EXPECT_EQ(err, KTX_SUCCESS) << "Failed to load converted KTX2 from C++ stream: " << ktxErrorString(err);
        ASSERT_NE(dstTexture2, nullptr) << "Destination KTX2 is null";
    }

    // Should be a clone of the same texture
    expectSameTextureContent(srcTexture2.handle<ktxTexture>(), dstTexture2.handle<ktxTexture>());
}

}  // namespace

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);

    if (!::testing::FLAGS_gtest_list_tests)
    {
        if (argc != 2)
        {
            std::cerr << "Usage: " << argv[0] << " <test resources path>\n";
            return -1;
        }

        fs::path resourcesPath;
        std::vector<std::u8string> u8argv;
        InitUTF8CLI(argc, argv, u8argv);
        resourcesPath = u8argv[1];
        resourcesPath /= "";  // Ensure trailing / so path will be handled as a directory.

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
        ktxPath = resourcesPath / u8"ktx/";
        ktx2Path = resourcesPath / u8"ktx2/";
    }

    return RUN_ALL_TESTS();
}
