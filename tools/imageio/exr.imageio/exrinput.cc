// -*- tab-width: 4; -*-
// vi: set sw=2 ts=4 expandtab:

// Copyright 2022 The Khronos Group Inc.
// SPDX-License-Identifier: Apache-2.0

#include "imageio.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>
#define TINYEXR_IMPLEMENTATION
#define TEXR_ASSERT(x) assert(x)
// Use tinyexr.h from basis_universal because it is self-contained. By default
// tinyexr.h uses miniz but the astc-encoder has decided to use the stb_zlib
// so have omitted miniz.h from their source. It is easier to use the one from
// basis_universal than figure out how to make stb_zlib or standard zlib
// available. The tinyexr versions appear broadly similar but I have not found
// a way to determine the version from the .h file.
#include "basis_universal/encoder/3rdparty/tinyexr.h"
#include <KHR/khr_df.h>
#include "dfd.h"

#include <fmt/format.h>

//
// Documentation on the OpenEXR format can be found at:
// https://openexr.readthedocs.io/en/latest/
// More information about OpenEXR including sample images can be found at:
// https://www.openexr.com/
//

class ExrInput final : public ImageInput {
public:
    ExrInput() : ImageInput("exr") {
        // InitEXRVersion(&version); // No need to call, no such function
        InitEXRHeader(&header);
        InitEXRImage(&image);
    }
    ~ExrInput() {
        // FreeEXRVersion(&version); // No need to call, no such function
        if (image.width != 0 && image.height != 0) {
            FreeEXRImage(&image);
        }
        FreeEXRHeader(&header);
        FreeEXRErrorMessage(err);
    }
    virtual void open(ImageSpec&) override;

    virtual void readImage(void* buffer, size_t bufferByteCount,
                           uint32_t subimage = 0, uint32_t miplevel = 0,
                           const FormatDescriptor& targetFormat = FormatDescriptor()) override;
    /// Read a single scanline (all channels) of native data into contiguous
    /// memory.
    virtual void readNativeScanline(void* /*buffer*/, size_t /*bufferByteCount*/,
                                    uint32_t /*y*/, uint32_t /*z*/,
                                    uint32_t /*subimage*/, uint32_t /*miplevel*/) override { };

    void slurp();

private:
    std::vector<unsigned char> exrBuffer;

private:
    EXRVersion version;
    EXRHeader header;
    EXRImage image;
    std::array<std::optional<uint32_t>, 4> channels{};
    bool isLuminance = false;
    int ec = 0;
    const char* err = nullptr;
};

ImageInput* exrInputCreate() {
    return new ExrInput;
}

const char* exrInputExtensions[] = { "exr", nullptr };

void ExrInput::slurp() {
    size_t exrByteLength;

    isp->seekg(0, isp->end);
    exrByteLength = isp->tellg();
    isp->seekg(0, isp->beg);

    exrBuffer.resize(exrByteLength);
    isp->read(reinterpret_cast<char*>(exrBuffer.data()), exrByteLength);
}

void ExrInput::open(ImageSpec& newspec) {
    assert(isp != nullptr && "ImageInput not properly opened");

    {
        unsigned char versionData[tinyexr::kEXRVersionSize];
        isp->read(reinterpret_cast<char*>(versionData), tinyexr::kEXRVersionSize);
        if (isp->fail())
           throwOnReadFailure();
        isp->seekg(0);

        ec = ParseEXRVersionFromMemory(&version, versionData, tinyexr::kEXRVersionSize);
        if (ec == TINYEXR_ERROR_INVALID_MAGIC_NUMBER)
            throw different_format();
        if (ec != TINYEXR_SUCCESS)
            throw std::runtime_error(fmt::format("EXR version decode error: {}.", ec));
    }

    // It's an EXR file
    slurp();

    ec = ParseEXRHeaderFromMemory(&header, &version, exrBuffer.data(), exrBuffer.size(), &err);
    if (ec != TINYEXR_SUCCESS)
        throw std::runtime_error(fmt::format("EXR header decode error: {} - {}.", ec, err));

    // Classify channels: support standard RGBA subsets, single-channel "Y" (greyscale),
    // and luminance-alpha ("Y", "A").
    channels = {};
    isLuminance = false;
    uint32_t recognizedChannelCount = 0;
    khr_df_model_e colorModel = KHR_DF_MODEL_RGBSDA;
    std::vector<uint32_t> recognizedSourceChannels;

    std::optional<uint32_t> yChannel;
    bool hasX = false;
    bool hasRY = false;
    bool hasBY = false;
    bool hasColoredAlpha = false;
    std::vector<const char*> unrecognizedNames;

    for (int i = 0; i < header.num_channels; ++i) {
        const char* channelName = header.channels[i].name;
        const auto idx = static_cast<uint32_t>(i);
        if (std::strcmp(channelName, "R") == 0) {
            channels[0] = idx;
        } else if (std::strcmp(channelName, "G") == 0) {
            channels[1] = idx;
        } else if (std::strcmp(channelName, "B") == 0) {
            channels[2] = idx;
        } else if (std::strcmp(channelName, "A") == 0) {
            channels[3] = idx;
        } else {
            if (std::strcmp(channelName, "Y") == 0) {
                yChannel = idx;
            } else if (std::strcmp(channelName, "X") == 0) {
                hasX = true;
            } else if (std::strcmp(channelName, "RY") == 0) {
                hasRY = true;
            } else if (std::strcmp(channelName, "BY") == 0) {
                hasBY = true;
            } else if (std::strcmp(channelName, "AR") == 0 ||
                       std::strcmp(channelName, "AG") == 0 ||
                       std::strcmp(channelName, "AB") == 0) {
                hasColoredAlpha = true;
            }
            unrecognizedNames.push_back(channelName);
        }
    }

    if (hasColoredAlpha) {
        throw std::runtime_error(
            "EXR load error: Per-channel alpha (AR, AG, AB) images are not supported.");
    }

    const bool hasRGB =
        channels[0].has_value() || channels[1].has_value() || channels[2].has_value();
    if (yChannel.has_value() && (hasRY || hasBY) && !hasRGB) {
        throw std::runtime_error(
            "EXR load error: Luminance/chroma (Y, RY, BY) images are not supported.");
    }

    const bool isSingleChannelY = header.num_channels == 1 && yChannel.has_value();
    const bool isLuminanceAlpha =
        yChannel.has_value() && channels[3].has_value() && !hasRGB && !hasX;

    if (isSingleChannelY || isLuminanceAlpha) {
        // Luminance ("Y") or luminance-alpha ("Y", "A") greyscale EXR image. Replicate Y
        // across RGB when expanding to 3/4-channel targets, preserving A (or default 1.0).
        isLuminance = true;
        colorModel = KHR_DF_MODEL_YUVSDA;
        channels = {*yChannel, *yChannel, *yChannel, channels[3]};
        recognizedSourceChannels.push_back(*yChannel);
        if (channels[3].has_value()) {
            recognizedSourceChannels.push_back(*channels[3]);
        }
        recognizedChannelCount = static_cast<uint32_t>(recognizedSourceChannels.size());

        for (const char* channelName : unrecognizedNames) {
            if (std::strcmp(channelName, "Y") != 0) {
                warning(fmt::format("EXR load warning: Unrecognized channel \"{}\" is ignored.",
                                    channelName));
            }
        }
    } else {
        for (const auto& ch : channels) {
            if (ch.has_value()) {
                ++recognizedChannelCount;
                recognizedSourceChannels.push_back(*ch);
            }
        }

        if (recognizedChannelCount == 0) {
            throw std::runtime_error(
                "EXR load error: File contains no recognized channels "
                "(expected R, G, B, A, Y, or Y and A).");
        }

        for (const char* channelName : unrecognizedNames) {
            warning(fmt::format("EXR load warning: Unrecognized channel \"{}\" is ignored.",
                                channelName));
        }
    }

    // Determine file data format from recognized channels
    uint32_t bitDepth = 0;
    ImageInputFormatType formatType = ImageInputFormatType::exr_float;
    int qualifiers = 0;

    for (uint32_t i : recognizedSourceChannels) {
        const auto type = header.channels[i].pixel_type;
        switch (type) {
        case TINYEXR_PIXELTYPE_FLOAT:
            bitDepth = std::max(bitDepth, 32u);
            formatType = ImageInputFormatType::exr_float;
            qualifiers = KHR_DF_SAMPLE_DATATYPE_SIGNED | KHR_DF_SAMPLE_DATATYPE_FLOAT;
            break;
        case TINYEXR_PIXELTYPE_HALF:
            bitDepth = std::max(bitDepth, 16u);
            formatType = ImageInputFormatType::exr_float;
            qualifiers = KHR_DF_SAMPLE_DATATYPE_SIGNED | KHR_DF_SAMPLE_DATATYPE_FLOAT;
            break;
        case TINYEXR_PIXELTYPE_UINT:
            bitDepth = std::max(bitDepth, 32u);
            formatType = ImageInputFormatType::exr_uint;
            qualifiers = 0;
            break;
        default:
            throw std::runtime_error(fmt::format("EXR header decode error: Not supported pixel type: {}.", type));
        }
    }

    const uint32_t width = header.data_window.max_x - header.data_window.min_x + 1;
    const uint32_t height = header.data_window.max_y - header.data_window.min_y + 1;

    // Use "chromaticities" attribute, if present, to determine color primaries.
    // Per the EXR spec. in the absence of chromaticities, use bt.709.
    khr_df_primaries_e colorPrimaries = KHR_DF_PRIMARIES_BT709;
    for (int i = 0; i < header.num_custom_attributes; ++i) {
        auto attributeName = std::string_view(header.custom_attributes[i].name);
        if (attributeName == "chromaticities") {
            int expectedSize = 8 * sizeof(float);
            if (header.custom_attributes[i].size != expectedSize) {
                throw std::runtime_error(fmt::format("EXR chromaticities attribute decode error: Expected size {} but got {}.",
                    expectedSize, header.custom_attributes[i].size));
            }
            const float* chromaticities = (const float*)header.custom_attributes[i].value;
            Primaries primaries;
            primaries.Rx = chromaticities[0];
            primaries.Ry = chromaticities[1];
            primaries.Gx = chromaticities[2];
            primaries.Gy = chromaticities[3];
            primaries.Bx = chromaticities[4];
            primaries.By = chromaticities[5];
            primaries.Wx = chromaticities[6];
            primaries.Wy = chromaticities[7];
            colorPrimaries = findMapping(&primaries, 0.002f);
        }
    }

    // Per the OpenEXR specification, floating-point color channels (R, G, B or Y) are
    // stored premultiplied by alpha when an A channel is present.
    const bool hasAlpha = channels[3].has_value();
    const bool hasColor = hasRGB || isLuminance;
    const khr_df_flags_e alphaFlag =
        (hasAlpha && hasColor && formatType == ImageInputFormatType::exr_float)
            ? KHR_DF_FLAG_ALPHA_PREMULTIPLIED
            : KHR_DF_FLAG_ALPHA_STRAIGHT;

    images.emplace_back(ImageSpec(
                            width,
                            height,
                            1,
                            // We make TinyEXR decode to top-left.
                            ImageSpec::Origin(ImageSpec::Origin::eLeft, ImageSpec::Origin::eTop),
                            recognizedChannelCount,
                            bitDepth,
                            static_cast<khr_df_sample_datatype_qualifiers_e>(qualifiers),
                            KHR_DF_TRANSFER_LINEAR,
                            colorPrimaries,
                            colorModel,
                            alphaFlag),
                        formatType);

    newspec = spec();
}

/// @brief Read an entire image into contiguous memory performing conversions
/// to @a requestFormat.
///
/// Supported conversions are half->[half,float,uint], float->float, and uint->uint.
void ExrInput::readImage(void* outputBuffer, size_t bufferByteCount,
        uint32_t subimage, uint32_t miplevel,
        const FormatDescriptor& requestFormat) {
    assert(subimage == 0); (void) subimage;
    assert(miplevel == 0); (void) miplevel;

    const auto& targetFormat = requestFormat.isUnknown() ? spec().format() : requestFormat;

    // Determine and verify requested format conversions
    if (!targetFormat.sameUnitAllChannels() || targetFormat.samples.empty())
        throw std::runtime_error(fmt::format("EXR load error: "
                "Requested format conversion to different channels is not supported."));

    const auto numTargetChannels = targetFormat.channelCount();
    if (numTargetChannels == 0 || numTargetChannels > channels.size()) {
        throw std::runtime_error(fmt::format(
            "EXR load error: Requested decode into {} channels is not supported.",
            numTargetChannels));
    }

    const auto targetBitDepth = targetFormat.samples[0].bitLength + 1;
    const bool targetL = targetFormat.samples[0].qualifierLinear;
    const bool targetE = targetFormat.samples[0].qualifierExponent;
    const bool targetS = targetFormat.samples[0].qualifierSigned;
    const bool targetF = targetFormat.samples[0].qualifierFloat;

    // TinyEXR only supports half->[half,float,uint], float->float, uint->uint conversions
    int requestedType = 0;
    if (targetBitDepth == 16 && !targetE && !targetL && targetS && targetF)
        requestedType = TINYEXR_PIXELTYPE_HALF;
    else if (targetBitDepth == 32 && !targetE && !targetL && targetS && targetF)
        requestedType = TINYEXR_PIXELTYPE_FLOAT;
    else if (targetBitDepth == 32 && !targetE && !targetL && !targetS && !targetF)
        requestedType = TINYEXR_PIXELTYPE_UINT;
    else
        throw std::runtime_error(fmt::format("EXR load error: "
                "Requested format conversion to {}-bit{}{}{}{} is not supported.",
                targetBitDepth,
                targetL ? " Linear" : "",
                targetE ? " Exponent" : "",
                targetS ? " Signed" : "",
                targetF ? " Float" : ""));

    const auto isRecognizedChannel = [&](uint32_t channelIndex) {
        return std::any_of(channels.begin(), channels.end(), [&](const auto& ch) {
            return ch.has_value() && *ch == channelIndex;
        });
    };

    for (int i = 0; i < header.num_channels; ++i) {
        if (isRecognizedChannel(static_cast<uint32_t>(i))) {
            header.requested_pixel_types[i] = requestedType;
            if (header.pixel_types[i] != TINYEXR_PIXELTYPE_HALF &&
                header.pixel_types[i] != requestedType) {
                throw std::runtime_error(fmt::format(
                    "EXR load error: "
                    "Requested format conversion from the input type is not supported."));
            }
        } else {
            // Preserve the native pixel type of unrecognized/ignored channels so TinyEXR
            // does not reject or fail trying to convert them to requestedType.
            header.requested_pixel_types[i] = header.pixel_types[i];
        }
    }

    // Load image version
    EXRVersion exr_version;
    ec = ParseEXRVersionFromMemory(&exr_version, exrBuffer.data(), exrBuffer.size());
    if (ec != TINYEXR_SUCCESS)
        throw std::runtime_error(
            fmt::format("EXR load error: {} - {}.", ec, "Failed to parse EXR version"));
    if (exr_version.multipart || exr_version.non_image)
        throw std::runtime_error(
            fmt::format("EXR load error: {}.", "Unsupported EXR version (2.0)"));

    // Load image data

    // TinyEXR decodes images so that the first bytes in the returned buffer
    // are the top-left corner of the image with line_order == 0 "increasing Y"
    // and the bottom-left corner otherwise, "decreasing Y". Force a top-left
    // origin regardless of the line_order in the file. See
    // https://github.com/syoyo/tinyexr/issues/213 for more information.
    header.line_order = 0;
    ec = LoadEXRImageFromMemory(&image, &header, exrBuffer.data(), exrBuffer.size(), &err);
    if (ec != TINYEXR_SUCCESS)
        throw std::runtime_error(fmt::format("EXR load error: {} - {}.", ec, err));

    for (int i = 0; i < header.num_custom_attributes; i++) {
         EXRAttribute& attribute = header.custom_attributes[i];
         // names are null terminated
         if (strncmp(attribute.name, "envmap", 7) == 0) {
             throw std::runtime_error("EXR envmaps are not supported. Use exrenvmap to export"
                                  " images for each face and use those to create your KTX file.");
         }
    }
    if (header.tiled && header.tile_level_mode != TINYEXR_TILE_ONE_LEVEL)
        throw std::runtime_error(fmt::format("Multi-level tiled EXR images are not supported."));
    if ((header.tiled && image.tiles == nullptr) || (!header.tiled && image.images == nullptr))
        throw std::runtime_error(fmt::format("Invalid EXR file. {}",
            header.tiled ? "Tiled with no tiles" : "scanline with no images."));

    const auto height = static_cast<uint32_t>(image.height);
    const auto width = static_cast<uint32_t>(image.width);

    const auto expectedBufferByteCount = height * width * numTargetChannels * targetBitDepth / 8;
    if (bufferByteCount != expectedBufferByteCount)
        throw std::runtime_error(fmt::format("EXR load error: "
                "Provided target buffer size is {} does not match the expected value: {}.", bufferByteCount, expectedBufferByteCount));

    // Map each target output slot [0..numTargetChannels) to a source EXR channel or
    // defaultColor slot ({0, 0, 0, 1}, where slot 3 supplies 1.0 for missing alpha).
    std::array<std::optional<uint32_t>, 4> outputChannels = channels;
    std::array<uint32_t, 4> defaultChannelIndex = {0u, 1u, 2u, 3u};
    if (isLuminance && numTargetChannels == 2 &&
        (channels[3].has_value() || targetFormat.model() == KHR_DF_MODEL_YUVSDA)) {
        // Two-channel luminance-alpha target: output [Y, A] (or [Y, 1.0] if no A channel).
        outputChannels[1] = channels[3];
        defaultChannelIndex[1] = 3u;
    }

    // Copy tiled data
    const auto copyTiledData = [&](unsigned char* ptr, uint32_t dataSize, const void* defaultColor) {
        const auto sourcePtr = [&](uint32_t channel, uint32_t tile, uint32_t tx, uint32_t ty) {
            return reinterpret_cast<const unsigned char*>(image.tiles[tile].images[channel] + (ty * header.tile_size_x + tx) * dataSize);
        };

        for(int32_t tile = 0; tile < image.num_tiles; ++tile) {
            for (int32_t ty = 0; ty < image.tiles[tile].height; ++ty) {
                for (int32_t tx = 0; tx < image.tiles[tile].width; ++tx) {
                    auto x = image.tiles[tile].offset_x * header.tile_size_x + tx;
                    auto y = image.tiles[tile].offset_y * header.tile_size_y + ty;
                    auto* targetPixel = ptr + (y * width * numTargetChannels + x * numTargetChannels) * dataSize;
                    assert(targetPixel < ptr + bufferByteCount && "outputBuffer overrun loading tiled .exr");
                    for (uint32_t c = 0; c < numTargetChannels; ++c) {
                        if (outputChannels[c].has_value()) {
                            std::memcpy(targetPixel + c * dataSize, sourcePtr(*outputChannels[c], tile, tx, ty), dataSize);
                        } else {
                            std::memcpy(targetPixel + c * dataSize, static_cast<const uint8_t*>(defaultColor) + defaultChannelIndex[c] * dataSize, dataSize);
                        }
                    }
                }
            }
        }
    };

    // Copy scanline data
    const auto copyScanlineData = [&](unsigned char* ptr, uint32_t dataSize, const void* defaultColor) {
        const auto sourcePtr = [&](uint32_t channel, uint32_t x, uint32_t y) {
            return reinterpret_cast<const unsigned char*>(image.images[channel] + (y * width + x) * dataSize);
        };

        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                auto* targetPixel = ptr + (y * width * numTargetChannels + x * numTargetChannels) * dataSize;
                assert(targetPixel < ptr + bufferByteCount && "outputBuffer overrun loading scanline .exr");
                for (uint32_t c = 0; c < numTargetChannels; ++c) {
                    if (outputChannels[c].has_value()) {
                        std::memcpy(targetPixel + c * dataSize, sourcePtr(*outputChannels[c], x, y), dataSize);
                    } else {
                        std::memcpy(targetPixel + c * dataSize, static_cast<const uint8_t*>(defaultColor) + defaultChannelIndex[c] * dataSize, dataSize);
                    }
                }
            }
        }
    };

    switch (requestedType) {
    case TINYEXR_PIXELTYPE_HALF: {
        uint16_t defaultColor[] = { 0x0000, 0x0000, 0x0000, 0x3C00 }; // { 0.h, 0.h, 0.h,1.h }
        if (header.tiled)
            copyTiledData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        else
            copyScanlineData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        break;
    }
    case TINYEXR_PIXELTYPE_FLOAT: {
        float defaultColor[] = { 0.f, 0.f, 0.f, 1.f };
        if (header.tiled)
            copyTiledData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        else
            copyScanlineData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        break;
    }
    case TINYEXR_PIXELTYPE_UINT: {
        uint32_t defaultColor[] = { 0, 0, 0, 1 };
        if (header.tiled)
            copyTiledData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        else
            copyScanlineData(reinterpret_cast<unsigned char*>(outputBuffer), sizeof(defaultColor[0]), &defaultColor[0]);
        break;
    }
    default:
        assert(false && "Internal error");
        break;
    }
}
