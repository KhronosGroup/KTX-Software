// -*- tab-width: 4; -*-
// vi: set sw=2 ts=4 expandtab:

// Copyright 2026 The Khronos Group Inc.
// SPDX-License-Identifier: Apache-2.0

#include <KHR/khr_df.h>
#include "basis_universal/encoder/3rdparty/tinyexr.h"
#include "gtest/gtest.h"
#include "imageio.h"
#include "imageio_utility.h"
#include "platform_utils.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {

struct ChannelSpec {
    std::string name;
    int pixelType;
    std::vector<uint8_t> data;  // width * height * sizeof(pixelType)
};

size_t pixelTypeSize(int pixelType) {
    switch (pixelType) {
    case TINYEXR_PIXELTYPE_HALF:
        return sizeof(uint16_t);
    case TINYEXR_PIXELTYPE_FLOAT:
        return sizeof(float);
    case TINYEXR_PIXELTYPE_UINT:
        return sizeof(uint32_t);
    default:
        return 0;
    }
}

template <typename T>
std::vector<uint8_t> packValues(const std::vector<T>& values) {
    std::vector<uint8_t> bytes(values.size() * sizeof(T));
    std::memcpy(bytes.data(), values.data(), bytes.size());
    return bytes;
}

std::vector<uint8_t> packHalfsFromFloats(const std::vector<float>& values) {
    std::vector<uint8_t> bytes(values.size() * sizeof(uint16_t));
    for (size_t i = 0; i < values.size(); ++i) {
        const uint16_t h = imageio::float_to_half(values[i]);
        std::memcpy(bytes.data() + i * sizeof(uint16_t), &h, sizeof(uint16_t));
    }
    return bytes;
}

// Writes a minimal uncompressed OpenEXR scanline file via TinyEXR.
std::vector<uint8_t> buildScanlineExr(uint32_t width, uint32_t height,
                                      const std::vector<ChannelSpec>& channels) {
    EXRHeader header;
    InitEXRHeader(&header);
    EXRImage image;
    InitEXRImage(&image);

    const int numChannels = static_cast<int>(channels.size());
    header.num_channels = numChannels;
    header.compression_type = TINYEXR_COMPRESSIONTYPE_NONE;
    std::vector<EXRChannelInfo> channelInfos(channels.size());
    std::vector<int> pixelTypes(channels.size());
    std::vector<int> requestedPixelTypes(channels.size());
    std::vector<std::vector<uint8_t>> inputStorage(channels.size());
    std::vector<unsigned char*> imagePtrs(channels.size());

    for (size_t i = 0; i < channels.size(); ++i) {
        std::memset(&channelInfos[i], 0, sizeof(EXRChannelInfo));
        const size_t copyLen = std::min(channels[i].name.size(), sizeof(channelInfos[i].name) - 1);
        std::memcpy(channelInfos[i].name, channels[i].name.data(), copyLen);
        channelInfos[i].x_sampling = 1;
        channelInfos[i].y_sampling = 1;

        // TinyEXR's saver expects input buffer as FLOAT for HALF/FLOAT channels and
        // converts FLOAT -> HALF on write according to requested_pixel_types.
        if (channels[i].pixelType == TINYEXR_PIXELTYPE_HALF) {
            const size_t pixelCount = static_cast<size_t>(width) * height;
            inputStorage[i].resize(pixelCount * sizeof(float));
            for (size_t p = 0; p < pixelCount; ++p) {
                uint16_t h = 0;
                std::memcpy(&h, channels[i].data.data() + p * sizeof(uint16_t), sizeof(uint16_t));
                const float f = imageio::half_to_float(h);
                std::memcpy(inputStorage[i].data() + p * sizeof(float), &f, sizeof(float));
            }
            pixelTypes[i] = TINYEXR_PIXELTYPE_FLOAT;
            requestedPixelTypes[i] = TINYEXR_PIXELTYPE_HALF;
        } else {
            inputStorage[i] = channels[i].data;
            pixelTypes[i] = channels[i].pixelType;
            requestedPixelTypes[i] = channels[i].pixelType;
        }
        imagePtrs[i] = inputStorage[i].data();
    }

    header.channels = channelInfos.data();
    header.pixel_types = pixelTypes.data();
    header.requested_pixel_types = requestedPixelTypes.data();

    image.num_channels = numChannels;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.images = imagePtrs.data();

    unsigned char* mem = nullptr;
    const char* err = nullptr;
    const size_t size = SaveEXRImageToMemory(&image, &header, &mem, &err);
    EXPECT_GT(size, 0u) << (err ? err : "SaveEXRImageToMemory failed");

    std::vector<uint8_t> out;
    if (size > 0 && mem != nullptr) {
        out.assign(mem, mem + size);
    }
    std::free(mem);
    FreeEXRErrorMessage(err);
    return out;
}

template <typename T>
void appendLE(std::vector<uint8_t>& buf, T value) {
    if constexpr (std::is_same_v<T, float>) {
        appendLE<uint32_t>(buf, imageio::bit_cast<uint32_t>(value));
    } else {
        using UnsignedT = std::make_unsigned_t<T>;
        const auto uval = static_cast<UnsignedT>(value);
        for (size_t i = 0; i < sizeof(UnsignedT); ++i) {
            buf.push_back(static_cast<uint8_t>((uval >> (i * 8)) & 0xFFu));
        }
    }
}

void writeU64LE(uint8_t* dst, uint64_t value) {
    for (size_t i = 0; i < sizeof(uint64_t); ++i) {
        dst[i] = static_cast<uint8_t>((value >> (i * 8)) & 0xFFu);
    }
}

void appendAttr(std::vector<uint8_t>& buf, const char* name, const char* type,
                const std::vector<uint8_t>& payload) {
    buf.insert(buf.end(), name, name + std::strlen(name) + 1);
    buf.insert(buf.end(), type, type + std::strlen(type) + 1);
    appendLE<int32_t>(buf, static_cast<int32_t>(payload.size()));
    buf.insert(buf.end(), payload.begin(), payload.end());
}

// Writes a minimal uncompressed single-level tiled OpenEXR 2.0 file.
std::vector<uint8_t> buildTiledExr(uint32_t width, uint32_t height, uint32_t tileSizeX,
                                   uint32_t tileSizeY,
                                   const std::vector<ChannelSpec>& channels) {
    std::vector<uint8_t> out;
    // Magic number + version 2 with tiled bit (0x200).
    appendLE<uint32_t>(out, 20000630u);
    appendLE<uint32_t>(out, 2u | 0x200u);

    // channels attribute
    {
        std::vector<uint8_t> chlist;
        for (const auto& ch : channels) {
            chlist.insert(chlist.end(), ch.name.begin(), ch.name.end());
            chlist.push_back(0);
            appendLE<int32_t>(chlist, ch.pixelType);
            chlist.push_back(0);  // pLinear
            chlist.push_back(0);
            chlist.push_back(0);
            chlist.push_back(0);
            appendLE<int32_t>(chlist, 1);  // xSampling
            appendLE<int32_t>(chlist, 1);  // ySampling
        }
        chlist.push_back(0);  // end of chlist
        appendAttr(out, "channels", "chlist", chlist);
    }

    // compression = NO_COMPRESSION (0)
    appendAttr(out, "compression", "compression", {0});

    // dataWindow / displayWindow
    {
        std::vector<uint8_t> box;
        appendLE<int32_t>(box, 0);
        appendLE<int32_t>(box, 0);
        appendLE<int32_t>(box, static_cast<int32_t>(width - 1));
        appendLE<int32_t>(box, static_cast<int32_t>(height - 1));
        appendAttr(out, "dataWindow", "box2i", box);
        appendAttr(out, "displayWindow", "box2i", box);
    }

    // lineOrder = INCREASING_Y (0)
    appendAttr(out, "lineOrder", "lineOrder", {0});

    // pixelAspectRatio = 1.0f
    {
        std::vector<uint8_t> f;
        appendLE<float>(f, 1.0f);
        appendAttr(out, "pixelAspectRatio", "float", f);
    }

    // screenWindowCenter = (0, 0), screenWindowWidth = 1.0f
    {
        std::vector<uint8_t> v2f;
        appendLE<float>(v2f, 0.0f);
        appendLE<float>(v2f, 0.0f);
        appendAttr(out, "screenWindowCenter", "v2f", v2f);
        std::vector<uint8_t> sw;
        appendLE<float>(sw, 1.0f);
        appendAttr(out, "screenWindowWidth", "float", sw);
    }

    // tiles attribute: xSize, ySize, mode (ONE_LEVEL=0 | ROUND_DOWN=0)
    {
        std::vector<uint8_t> td;
        appendLE<uint32_t>(td, tileSizeX);
        appendLE<uint32_t>(td, tileSizeY);
        td.push_back(0);  // ONE_LEVEL
        appendAttr(out, "tiles", "tiledesc", td);
    }

    // End of header
    out.push_back(0);

    const uint32_t numTilesX = (width + tileSizeX - 1) / tileSizeX;
    const uint32_t numTilesY = (height + tileSizeY - 1) / tileSizeY;
    const uint32_t numTiles = numTilesX * numTilesY;

    const size_t offsetTablePos = out.size();
    out.resize(offsetTablePos + numTiles * sizeof(uint64_t), 0);

    uint32_t tileIndex = 0;
    for (uint32_t ty = 0; ty < numTilesY; ++ty) {
        for (uint32_t tx = 0; tx < numTilesX; ++tx) {
            writeU64LE(out.data() + offsetTablePos + tileIndex * sizeof(uint64_t),
                       static_cast<uint64_t>(out.size()));
            ++tileIndex;

            const uint32_t tileW = std::min(tileSizeX, width - tx * tileSizeX);
            const uint32_t tileH = std::min(tileSizeY, height - ty * tileSizeY);

            std::vector<uint8_t> tilePayload;
            for (uint32_t y = 0; y < tileH; ++y) {
                const uint32_t imgY = ty * tileSizeY + y;
                for (const auto& ch : channels) {
                    const size_t bpp = pixelTypeSize(ch.pixelType);
                    const size_t rowStart =
                        (static_cast<size_t>(imgY) * width + tx * tileSizeX) * bpp;
                    const auto rowBegin = ch.data.begin() + static_cast<std::ptrdiff_t>(rowStart);
                    const auto rowEnd = rowBegin + static_cast<std::ptrdiff_t>(tileW * bpp);
                    tilePayload.insert(tilePayload.end(), rowBegin, rowEnd);
                }
            }

            appendLE<int32_t>(out, static_cast<int32_t>(tx));
            appendLE<int32_t>(out, static_cast<int32_t>(ty));
            appendLE<int32_t>(out, 0);  // levelX
            appendLE<int32_t>(out, 0);  // levelY
            appendLE<int32_t>(out, static_cast<int32_t>(tilePayload.size()));
            out.insert(out.end(), tilePayload.begin(), tilePayload.end());
        }
    }

    return out;
}

class TempExrFile {
  public:
    explicit TempExrFile(const std::vector<uint8_t>& bytes) {
        static std::atomic<uint64_t> counter{0};
        const auto id = counter.fetch_add(1, std::memory_order_relaxed);
        const auto stamp = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const auto* testInfo = ::testing::UnitTest::GetInstance()->current_test_info();
        const std::string testName = testInfo ? testInfo->name() : "unknown";
        path_ = std::filesystem::temp_directory_path() /
                ("ktx_exr_unittest_" + testName + "_" + std::to_string(stamp) + "_" +
                 std::to_string(id) + ".exr");
        std::ofstream ofs(path_, std::ios::binary | std::ios::trunc);
        EXPECT_TRUE(ofs.is_open());
        ofs.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        EXPECT_TRUE(ofs.good());
    }

    TempExrFile(const TempExrFile&) = delete;
    TempExrFile& operator=(const TempExrFile&) = delete;
    TempExrFile(TempExrFile&&) = delete;
    TempExrFile& operator=(TempExrFile&&) = delete;

    ~TempExrFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    std::string path() const { return from_u8string(path_.u8string()); }

  private:
    std::filesystem::path path_;
};

template <typename Fn>
void expectThrowsContaining(Fn&& fn, std::string_view expectedSubstr) {
    try {
        fn();
        FAIL() << "Expected std::runtime_error containing \"" << expectedSubstr
               << "\", but nothing was thrown.";
    } catch (const std::runtime_error& e) {
        EXPECT_NE(std::string_view(e.what()).find(expectedSubstr), std::string_view::npos)
            << "Actual message: " << e.what();
    }
}

FormatDescriptor makeFloatFormat(uint32_t channels, uint32_t bits,
                                 khr_df_model_e model = KHR_DF_MODEL_RGBSDA) {
    return FormatDescriptor(
        channels, bits,
        static_cast<khr_df_sample_datatype_qualifiers_e>(
            KHR_DF_SAMPLE_DATATYPE_SIGNED | KHR_DF_SAMPLE_DATATYPE_FLOAT),
        KHR_DF_TRANSFER_LINEAR, KHR_DF_PRIMARIES_BT709, model);
}

FormatDescriptor makeUintFormat(uint32_t channels,
                                khr_df_model_e model = KHR_DF_MODEL_RGBSDA) {
    return FormatDescriptor(channels, 32, static_cast<khr_df_sample_datatype_qualifiers_e>(0),
                            KHR_DF_TRANSFER_LINEAR, KHR_DF_PRIMARIES_BT709, model);
}

TEST(ExrInputTest, UnrecognizedChannelsOnlyThrows) {
    const std::vector<float> pixels = {0.1f, 0.2f, 0.3f, 0.4f};

    // Single depth channel "Z"
    {
        const TempExrFile file(
            buildScanlineExr(2, 2, {{"Z", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)}}));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "no recognized channels");
    }

    // Depth + Stencil ("D", "S")
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"D", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"S", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "no recognized channels");
    }

    // Position/Normal/XYZ AOV ("X", "Y", "Z"): "Y" must not be treated as greyscale.
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"X", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
            {"Y", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
            {"Z", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "no recognized channels");
    }

    // Prefixed layer channels only ("layer.R", "layer.G", "layer.B")
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"layer.B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"layer.G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"layer.R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "no recognized channels");
    }
}

TEST(ExrInputTest, LuminanceChromaThrows) {
    const std::vector<float> pixels = {0.25f, 0.5f, 0.75f, 1.0f};

    // Luminance/Chroma ("BY", "RY", "Y")
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"BY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"RY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Luminance/chroma");
    }

    // Luminance/Chroma + Alpha ("A", "BY", "RY", "Y") must not silently load black+alpha.
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"BY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"RY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Luminance/chroma");
    }
}

TEST(ExrInputTest, LuminanceAlphaScanlineFloat) {
    const std::vector<float> yValues = {0.25f, 0.5f, 1.5f, 4.0f};
    const std::vector<float> aValues = {0.0f, 0.25f, 0.75f, 1.0f};
    const TempExrFile file(buildScanlineExr(2, 2, {
        {"A", TINYEXR_PIXELTYPE_FLOAT, packValues(aValues)},
        {"Y", TINYEXR_PIXELTYPE_FLOAT, packValues(yValues)},
    }));

    std::vector<std::string> warnings;
    const auto warnCb = [&](const std::string& w) { warnings.push_back(w); };

    // Default (2-channel YUVSDA) read -> [Y, A]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        EXPECT_TRUE(warnings.empty());
        EXPECT_EQ(in->formatType(), ImageInputFormatType::exr_float);
        EXPECT_EQ(in->spec().format().channelCount(), 2u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);
        EXPECT_EQ(in->spec().format().samples[1].channelId, KHR_DF_CHANNEL_YUVSDA_ALPHA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 32u);

        std::vector<float> out(4u * 2u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 2 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 2 + 1], aValues[p]);
        }
    }

    // 1-channel -> [Y]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        std::vector<float> out(4u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(1, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p], yValues[p]);
        }
    }

    // 2-channel -> [Y, A]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        std::vector<float> out(4u * 2u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(2, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 2 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 2 + 1], aValues[p]);
        }
    }

    // 3-channel -> [Y, Y, Y]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        std::vector<float> out(4u * 3u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(3, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 3 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 3 + 1], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 3 + 2], yValues[p]);
        }
    }

    // 4-channel (ktx create path) -> [Y, Y, Y, A]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        std::vector<float> out(4u * 4u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 4 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 1], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 2], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 3], aValues[p]);
        }
    }
    EXPECT_TRUE(warnings.empty());
}

TEST(ExrInputTest, LuminanceAlphaHalfUintAndTiled) {
    // Scanline HALF -> RGBA32F (ktx create path) + LA16F
    {
        const std::vector<float> yValues = {0.5f, 1.0f, 2.0f, 8.0f};
        const std::vector<float> aValues = {0.25f, 0.5f, 0.75f, 1.0f};
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(aValues)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(yValues)},
        }));

        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().channelCount(), 2u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 16u);

        std::vector<float> out(4u * 4u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 4 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 1], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 2], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 3], aValues[p]);
        }
    }

    // Scanline UINT -> 2-ch and 4-ch UINT
    {
        const std::vector<uint32_t> yValues = {1u, 10u, 100u, 1000u};
        const std::vector<uint32_t> aValues = {2u, 20u, 200u, 2000u};
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_UINT, packValues(aValues)},
            {"Y", TINYEXR_PIXELTYPE_UINT, packValues(yValues)},
        }));

        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->formatType(), ImageInputFormatType::exr_uint);
        EXPECT_EQ(in->spec().format().channelCount(), 2u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);

        std::vector<uint32_t> out2(4u * 2u, 9999u);
        in->readImage(out2.data(), out2.size() * sizeof(uint32_t));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_EQ(out2[p * 2 + 0], yValues[p]);
            EXPECT_EQ(out2[p * 2 + 1], aValues[p]);
        }
    }

    // Tiled HALF with edge tiles (5x3 with 4x4 tiles) + extra ignored FLOAT Z channel
    {
        constexpr uint32_t width = 5;
        constexpr uint32_t height = 3;
        const size_t pixelCount = static_cast<size_t>(width) * height;
        std::vector<float> yValues(pixelCount);
        std::vector<float> aValues(pixelCount);
        std::vector<float> zValues(pixelCount, 99.0f);
        for (size_t i = 0; i < pixelCount; ++i) {
            yValues[i] = static_cast<float>(i + 1) * 0.25f;
            aValues[i] = static_cast<float>(i % 4) * 0.25f;
        }

        const TempExrFile file(buildTiledExr(width, height, 4, 4, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(aValues)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(yValues)},
            {"Z", TINYEXR_PIXELTYPE_FLOAT, packValues(zValues)},
        }));

        std::vector<std::string> warnings;
        auto in = ImageInput::open(
            file.path(), nullptr, [&](const std::string& w) { warnings.push_back(w); });
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().channelCount(), 2u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 16u);
        ASSERT_EQ(warnings.size(), 1u);
        EXPECT_NE(warnings[0].find("\"Z\""), std::string::npos);

        std::vector<float> out(pixelCount * 4u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
        for (size_t p = 0; p < pixelCount; ++p) {
            EXPECT_FLOAT_EQ(out[p * 4 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 1], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 2], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 3], aValues[p]);
        }
    }
}

TEST(ExrInputTest, SingleChannelYScanlineFloat) {
    const std::vector<float> yValues = {0.25f, 0.5f, 1.5f, 4.0f};
    const TempExrFile file(
        buildScanlineExr(2, 2, {{"Y", TINYEXR_PIXELTYPE_FLOAT, packValues(yValues)}}));

    std::vector<std::string> warnings;
    const auto warnCb = [&](const std::string& w) { warnings.push_back(w); };

    // Default (1-channel) read
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        EXPECT_TRUE(warnings.empty());
        EXPECT_EQ(in->formatType(), ImageInputFormatType::exr_float);
        EXPECT_EQ(in->spec().format().channelCount(), 1u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 32u);

        std::vector<float> out(4, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float));
        EXPECT_TRUE(warnings.empty());
        for (size_t i = 0; i < 4; ++i) {
            EXPECT_FLOAT_EQ(out[i], yValues[i]);
        }
    }

    // 1-, 2-, 3-, and 4-channel reads
    for (uint32_t targetCh : {1u, 2u, 3u, 4u}) {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        std::vector<float> out(4u * targetCh, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(targetCh, 32));
        for (size_t p = 0; p < 4; ++p) {
            for (uint32_t c = 0; c < targetCh; ++c) {
                const float expected = (c < 3) ? yValues[p] : 1.0f;
                EXPECT_FLOAT_EQ(out[p * targetCh + c], expected)
                    << "targetCh=" << targetCh << " p=" << p << " c=" << c;
            }
        }
    }
    // 2-channel YUVSDA (luminance-alpha) read of single-channel Y -> [Y, 1.0]
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        std::vector<float> out(4u * 2u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0,
                      makeFloatFormat(2, 32, KHR_DF_MODEL_YUVSDA));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 2 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 2 + 1], 1.0f);
        }
    }
}

TEST(ExrInputTest, SingleChannelYScanlineHalf) {
    const std::vector<float> yValues = {0.5f, 1.0f, 2.0f, 8.0f};
    const TempExrFile file(
        buildScanlineExr(2, 2, {{"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(yValues)}}));

    std::vector<std::string> warnings;
    const auto warnCb = [&](const std::string& w) { warnings.push_back(w); };

    // Read as RGBA16F
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->formatType(), ImageInputFormatType::exr_float);
        EXPECT_EQ(in->spec().format().channelCount(), 1u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 16u);

        std::vector<uint16_t> out(4u * 4u, 0xFFFFu);
        in->readImage(out.data(), out.size() * sizeof(uint16_t), 0, 0, makeFloatFormat(4, 16));
        for (size_t p = 0; p < 4; ++p) {
            const uint16_t expectedY = imageio::float_to_half(yValues[p]);
            EXPECT_EQ(out[p * 4 + 0], expectedY);
            EXPECT_EQ(out[p * 4 + 1], expectedY);
            EXPECT_EQ(out[p * 4 + 2], expectedY);
            EXPECT_EQ(out[p * 4 + 3], 0x3C00u);  // 1.0h
        }
    }

    // Read as RGBA32F (exact conversion path used by ktx create)
    {
        auto in = ImageInput::open(file.path(), nullptr, warnCb);
        ASSERT_NE(in, nullptr);
        std::vector<float> out(4u * 4u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 4 + 0], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 1], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 2], yValues[p]);
            EXPECT_FLOAT_EQ(out[p * 4 + 3], 1.0f);
        }
    }
    EXPECT_TRUE(warnings.empty());
}

TEST(ExrInputTest, SingleChannelYScanlineUint) {
    const std::vector<uint32_t> yValues = {0u, 7u, 42u, 1000u};
    const TempExrFile file(
        buildScanlineExr(2, 2, {{"Y", TINYEXR_PIXELTYPE_UINT, packValues(yValues)}}));

    std::vector<std::string> warnings;
    const auto warnCb = [&](const std::string& w) { warnings.push_back(w); };

    auto in = ImageInput::open(file.path(), nullptr, warnCb);
    ASSERT_NE(in, nullptr);
    EXPECT_EQ(in->formatType(), ImageInputFormatType::exr_uint);
    EXPECT_EQ(in->spec().format().channelCount(), 1u);
    EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);

    std::vector<uint32_t> out(4u * 4u, 9999u);
    in->readImage(out.data(), out.size() * sizeof(uint32_t), 0, 0, makeUintFormat(4));
    for (size_t p = 0; p < 4; ++p) {
        EXPECT_EQ(out[p * 4 + 0], yValues[p]);
        EXPECT_EQ(out[p * 4 + 1], yValues[p]);
        EXPECT_EQ(out[p * 4 + 2], yValues[p]);
        EXPECT_EQ(out[p * 4 + 3], 1u);
    }
    EXPECT_TRUE(warnings.empty());
}

TEST(ExrInputTest, SingleChannelYTiledWithEdgeTiles) {
    constexpr uint32_t width = 5;
    constexpr uint32_t height = 3;
    const size_t pixelCount = static_cast<size_t>(width) * height;
    std::vector<float> yValues(pixelCount);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            yValues[y * width + x] = static_cast<float>(y * 8 + x + 1) * 0.25f;
        }
    }

    const TempExrFile file(buildTiledExr(
        width, height, 4, 4, {{"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(yValues)}}));

    std::vector<std::string> warnings;
    auto in = ImageInput::open(
        file.path(), nullptr, [&](const std::string& w) { warnings.push_back(w); });
    ASSERT_NE(in, nullptr);
    EXPECT_EQ(in->spec().format().channelCount(), 1u);
    EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_YUVSDA);

    std::vector<float> out(pixelCount * 4u, -1.0f);
    in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
    for (size_t p = 0; p < pixelCount; ++p) {
        EXPECT_FLOAT_EQ(out[p * 4 + 0], yValues[p]);
        EXPECT_FLOAT_EQ(out[p * 4 + 1], yValues[p]);
        EXPECT_FLOAT_EQ(out[p * 4 + 2], yValues[p]);
        EXPECT_FLOAT_EQ(out[p * 4 + 3], 1.0f);
    }
    EXPECT_TRUE(warnings.empty());
}

TEST(ExrInputTest, SingleChannelRRemainsRedNotGreyscale) {
    const std::vector<float> rValues = {0.25f, 0.5f, 0.75f, 1.0f};
    const TempExrFile file(
        buildScanlineExr(2, 2, {{"R", TINYEXR_PIXELTYPE_FLOAT, packValues(rValues)}}));

    auto in = ImageInput::open(file.path());
    ASSERT_NE(in, nullptr);
    EXPECT_EQ(in->spec().format().channelCount(), 1u);
    EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_RGBSDA);

    std::vector<float> out(4u * 4u, -1.0f);
    in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(4, 32));
    for (size_t p = 0; p < 4; ++p) {
        EXPECT_FLOAT_EQ(out[p * 4 + 0], rValues[p]);
        EXPECT_FLOAT_EQ(out[p * 4 + 1], 0.0f);
        EXPECT_FLOAT_EQ(out[p * 4 + 2], 0.0f);
        EXPECT_FLOAT_EQ(out[p * 4 + 3], 1.0f);
    }
}

TEST(ExrInputTest, RgbaWithExtraUnrecognizedChannelsWarnsAndLoadsRgba) {
    const std::vector<float> rVals = {1.0f, 2.0f, 3.0f, 4.0f};
    const std::vector<float> gVals = {0.5f, 1.5f, 2.5f, 3.5f};
    const std::vector<float> bVals = {0.25f, 0.5f, 0.75f, 1.0f};
    const std::vector<float> aVals = {0.5f, 0.75f, 1.0f, 0.25f};
    const std::vector<float> auxVals = {10.0f, 20.0f, 30.0f, 40.0f};

    // 5 channels: RGBA as HALF, ignored Z as FLOAT.
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(aVals)},
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(bVals)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(gVals)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(rVals)},
            {"Z", TINYEXR_PIXELTYPE_FLOAT, packValues(auxVals)},
        }));

        std::vector<std::string> warnings;
        auto in = ImageInput::open(
            file.path(), nullptr, [&](const std::string& w) { warnings.push_back(w); });
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().channelCount(), 4u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_RGBSDA);
        EXPECT_EQ(in->spec().format().largestChannelBitLength(), 16u);

        std::vector<uint16_t> out(4u * 4u, 0xFFFFu);
        in->readImage(out.data(), out.size() * sizeof(uint16_t));
        ASSERT_EQ(warnings.size(), 1u);
        EXPECT_NE(warnings[0].find("\"Z\""), std::string::npos);

        for (size_t p = 0; p < 4; ++p) {
            EXPECT_EQ(out[p * 4 + 0], imageio::float_to_half(rVals[p]));
            EXPECT_EQ(out[p * 4 + 1], imageio::float_to_half(gVals[p]));
            EXPECT_EQ(out[p * 4 + 2], imageio::float_to_half(bVals[p]));
            EXPECT_EQ(out[p * 4 + 3], imageio::float_to_half(aVals[p]));
        }
    }

    // Valid RGB with auxiliary Y/RY/BY channels must load RGB and warn rather than reject.
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(bVals)},
            {"BY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(auxVals)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(gVals)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(rVals)},
            {"RY", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(auxVals)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(auxVals)},
        }));

        std::vector<std::string> warnings;
        auto in = ImageInput::open(
            file.path(), nullptr, [&](const std::string& w) { warnings.push_back(w); });
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().channelCount(), 3u);
        EXPECT_EQ(in->spec().format().model(), KHR_DF_MODEL_RGBSDA);
        EXPECT_EQ(warnings.size(), 3u);

        std::vector<float> out(4u * 3u, -1.0f);
        in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(3, 32));
        for (size_t p = 0; p < 4; ++p) {
            EXPECT_FLOAT_EQ(out[p * 3 + 0], rVals[p]);
            EXPECT_FLOAT_EQ(out[p * 3 + 1], gVals[p]);
            EXPECT_FLOAT_EQ(out[p * 3 + 2], bVals[p]);
        }
    }
}

TEST(ExrInputTest, ColoredAlphaThrows) {
    const std::vector<float> pixels = {0.25f, 0.5f, 0.75f, 1.0f};

    // Per-channel colored alpha alongside RGB ("AB", "AG", "AR", "B", "G", "R")
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"AB", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"AG", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"AR", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Per-channel alpha");
    }

    // Per-channel colored alpha only ("AB", "AG", "AR")
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"AB", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
            {"AG", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
            {"AR", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Per-channel alpha");
    }

    // Per-channel colored alpha even when scalar A is also present
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"AR", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Per-channel alpha");
    }

    // Per-channel colored alpha with luminance Y
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"AB", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"AG", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"AR", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"Y", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        expectThrowsContaining([&] { ImageInput::open(file.path()); }, "Per-channel alpha");
    }
}

TEST(ExrInputTest, PremultipliedAlphaFlag) {
    const std::vector<float> pixels = {0.25f, 0.5f, 0.75f, 1.0f};
    const std::vector<uint32_t> uintPixels = {1u, 2u, 3u, 4u};

    // Floating-point RGBA -> premultiplied
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_PREMULTIPLIED);
    }

    // Floating-point Y+A -> premultiplied
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
            {"Y", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_PREMULTIPLIED);
    }

    // RGB without alpha -> straight
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"B", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"G", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
            {"R", TINYEXR_PIXELTYPE_HALF, packHalfsFromFloats(pixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_STRAIGHT);
    }

    // Single-channel Y without alpha -> straight
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"Y", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_STRAIGHT);
    }

    // Alpha-only without color channels -> straight
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_FLOAT, packValues(pixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_STRAIGHT);
    }

    // Discrete UINT RGBA -> straight (UINT channels are integer IDs, not premultiplied radiance)
    {
        const TempExrFile file(buildScanlineExr(2, 2, {
            {"A", TINYEXR_PIXELTYPE_UINT, packValues(uintPixels)},
            {"B", TINYEXR_PIXELTYPE_UINT, packValues(uintPixels)},
            {"G", TINYEXR_PIXELTYPE_UINT, packValues(uintPixels)},
            {"R", TINYEXR_PIXELTYPE_UINT, packValues(uintPixels)},
        }));
        auto in = ImageInput::open(file.path());
        ASSERT_NE(in, nullptr);
        EXPECT_EQ(in->spec().format().flags(), KHR_DF_FLAG_ALPHA_STRAIGHT);
    }
}

TEST(ExrInputTest, TargetChannelCountExceedingFourThrows) {
    const std::vector<float> rValues = {0.25f, 0.5f, 0.75f, 1.0f};
    const TempExrFile file(
        buildScanlineExr(2, 2, {{"R", TINYEXR_PIXELTYPE_FLOAT, packValues(rValues)}}));

    auto in = ImageInput::open(file.path());
    ASSERT_NE(in, nullptr);

    std::vector<float> out(4u * 5u, 0.0f);
    expectThrowsContaining(
        [&] {
            in->readImage(out.data(), out.size() * sizeof(float), 0, 0, makeFloatFormat(5, 32));
        },
        "5 channels is not supported");
}

}  // namespace
