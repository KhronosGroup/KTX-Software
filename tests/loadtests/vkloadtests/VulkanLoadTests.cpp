/* -*- tab-width: 4; -*- */
/* vi: set sw=2 ts=4 expandtab: */

/*
 * Copyright 2017-2020 Mark Callow.
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @internal
 * @class VulkanLoadTests
 * @~English
 *
 * @brief Framework for Vulkan texture loading test samples.
 *
 * @author Mark Callow, github.com/MarkCallow.
 */

#include <exception>

#define _USE_MATH_DEFINES
#include <math.h>
#include <string>
#include <regex>

#include "VulkanLoadTests.h"
#include "Texture.h"
#include "Texture3d.h"
#include "TextureArray.h"
#include "TextureCubemap.h"
#include "TexturedCube.h"
#include "TextureMipmap.h"
#include "ltexceptions.h"

#define LT_VK_MAJOR_VERSION 1
#define LT_VK_MINOR_VERSION 0
#define LT_VK_PATCH_VERSION 0
#define LT_VK_VERSION VK_MAKE_VERSION(1, 0, 0)

VulkanLoadTests::VulkanLoadTests(const sampleInvocation samples[],
                                 const uint32_t numSamples,
                                 const char* const name)
                  : VulkanAppSDL(name, 1280, 720, LT_VK_VERSION, true),
                    siSamples(samples), sampleIndex(numSamples)
{
    pCurSample = nullptr;
}

VulkanLoadTests::~VulkanLoadTests()
{
    delete pCurSample;
}

bool
VulkanLoadTests::initialize(Args& args)
{
    if (!VulkanAppSDL::initialize(args))
        return false;

    fileWithOpts file;
    // To pass options with values to a test app, the form opt=val must be used,
    // otherwise this would would need to know about all such options.
    for (auto it = args.begin() + 1; it != args.end(); it++) {
        if (it->substr(0, 2).compare("--") == 0) {
            file.options.push_back(*it);
        } else {
            file.name = *it;
            this->infiles.push_back(file);
            file.clear();
        }
    }
    if (file.name.empty() && file.options.size() > 0) {
        std::stringstream message;
        message << "Unknown option";
        message << (file.options.size() == 1 ? ", " : "s, ");
        for (auto it = file.options.begin(); it != file.options.end(); it++) {
            message << *it << ", ";
        }
        message << "specified";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
            szName, message.str().c_str(), NULL);
        return false;
    }
    if (this->infiles.size() > 0) {
        sampleIndex.setNumSamples((uint32_t)this->infiles.size());
    }
    // Launch the first sample.
    invokeSample(Direction::eForward);
    return true;
}

void
VulkanLoadTests::finalize()
{
    delete pCurSample;
    VulkanAppSDL::finalize();
}

bool
VulkanLoadTests::doEvent(SDL_Event* event)
{
    bool result = false;

    switch (event->type) {
      case SDL_EVENT_KEY_UP:
        switch (event->key.key) {
          case 'q':
            quit = true;
            break;
          case 'n':
            ++sampleIndex;
            invokeSample(Direction::eForward);
            break;
          case 'p':
            --sampleIndex;
            invokeSample(Direction::eBack);
            break;
          default:
            result = true;
        }
        break;

      // On macOS drop events come also when Launch Pad sends a file open event.
      case SDL_EVENT_DROP_BEGIN:
        // Opens of multiple selected files from Finder/LaunchPad come as
        // a BEGIN, COMPLETE sequence per file. Only clear infiles after a
        // suitable pause between COMPLETE and BEGIN.
        if (event->drop.timestamp - dropCompleteTime > 500) {
            this->infiles.clear();
        }
        break;
      case SDL_EVENT_DROP_FILE:
        this->infiles.push_back(fileWithOpts(event->drop.data));
        break;
      case SDL_EVENT_DROP_COMPLETE:
        if (!this->infiles.empty()) {
            // Guard against the drop being text.
            dropCompleteTime = event->drop.timestamp;
            sampleIndex.setNumSamples((uint32_t)this->infiles.size());
            invokeSample(Direction::eForward);
        }
        break;
      case SDL_EVENT_USER:
        if (event->user.code == SwipeDetector::swipeGesture) {
            SwipeDetector::Direction direction
                = SwipeDetector::pointerToDirection(event->user.data1);
            switch (direction) {
              case SwipeDetector::Direction::left:
                ++sampleIndex;
                //SDL_Log("*********** Sample changed by swipe left **********");
                invokeSample(Direction::eForward);
                break;
              case SwipeDetector::Direction::right:
                --sampleIndex;
                //SDL_Log("*********** Sample changed by swipe right *********");
                invokeSample(Direction::eBack);
                break;
              default:
                result = true;
            }
        } else {
            result = true;
        }
        break;
      default:
        result = swipeDetector.doEvent(event);
    }
    
    if (result) {
        // Further processing required.
        if (pCurSample != nullptr)
            result = pCurSample->doEvent(event);  // Give sample a chance.
        if (result)
            return VulkanAppSDL::doEvent(event);  // Pass to base class.
    }
    return result;
}


void
VulkanLoadTests::windowResized()
{
    if (pCurSample != nullptr)
        pCurSample->resize(w_width, w_height);
}


void
VulkanLoadTests::drawFrame(uint32_t msTicks)
{
    if (pCurSample != nullptr)
        pCurSample->run(msTicks);

    VulkanAppSDL::drawFrame(msTicks);
}


void
VulkanLoadTests::getOverlayText(float xOffset, float yOffset)
{
    if (enableTextOverlay) {
        textOverlay->addText("Press \"n\" or 2-finger swipe left for next "
                             "sample, \"p\" or swipe right for previous.",
                             xOffset, yOffset, VulkanTextOverlay::alignLeft);
        yOffset += 20;
        textOverlay->addText("2-finger rotate or left mouse + drag to rotate.",
                             xOffset, yOffset, VulkanTextOverlay::alignLeft);
        yOffset += 20;
        textOverlay->addText("Pinch/zoom or right mouse + drag to change "
                             "object size.",
                             xOffset, yOffset, VulkanTextOverlay::alignLeft);
        yOffset += 20;
        if (pCurSample != nullptr) {
            pCurSample->getOverlayText(textOverlay, xOffset, yOffset);
        }
    }
}

void
VulkanLoadTests::invokeSample(Direction dir)
{
    const sampleInvocation* sampleInv
            = &siSamples[sampleIndex];

    prepared = false;  // Prevent any more rendering.
    if (pCurSample != nullptr) {
        vkctx.queue.waitIdle(); // Wait for current rendering to finish.
        delete pCurSample;
        // Certain events can be triggered during new sample initialization
        // while pCurSample is not valid, e.g. FOCUS_LOST caused by a Vulkan
        // validation failure raising a message box. Protect against problems
        // from this by indicating there is no current sample.
        pCurSample = nullptr;
    }

    uint32_t unsupportedTypeExceptions = 0;
    std::string fileTitle;
    for (;;) {
        try {
            if (this->infiles.size() > 0) {
                fileTitle = "Viewing file ";
                fileTitle += this->infiles[sampleIndex].name;
                pCurSample = showFile(this->infiles[sampleIndex]);
            } else {
                sampleInv = &siSamples[sampleIndex];
                pCurSample = sampleInv->createSample(vkctx, w_width, w_height,
                                                     sampleInv->args,
                                                     sBasePath);
            }
            break;
        } catch (unsupported_ttype& e) {
            (void)e; // To quiet unused variable warnings from some compilers.
            unsupportedTypeExceptions++;
            if (unsupportedTypeExceptions == sampleIndex.getNumSamples()) {
                std::string manyFailMessage =
                    "All of the specified samples or files use texture types "
                    "or features not supported on this platform.";
                const std::string& message = unsupportedTypeExceptions == 1 ?
                                       e.what() : manyFailMessage;
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,
                    this->infiles.size() > 0 ? fileTitle.c_str() : sampleInv->title,
                    message.c_str(),
                    NULL);
                exit(0);
            } else {
                dir == Direction::eForward ? ++sampleIndex : --sampleIndex;
            }
        } catch (bad_vulkan_alloc& e) {
            const SDL_MessageBoxButtonData buttons[] = {
                /* .flags, .buttonid, .text */
                { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Abort" },
            };
            const SDL_MessageBoxData messageboxdata = {
                SDL_MESSAGEBOX_ERROR,                           // .flags
                NULL,                                           // .window
                this->infiles.size() > 0 ?
                  fileTitle.c_str() : sampleInv->title,         // .title
                e.what(),                                       // .message
                SDL_arraysize(buttons),                         // .numbuttons
                buttons,                                        // .buttons
                NULL //&colorScheme                             // .colorScheme
            };
            int buttonid;
            if (!SDL_ShowMessageBox(&messageboxdata, &buttonid)) {
                SDL_Log("error displaying error message box");
                exit(1);
            }
            if (buttonid == 0) {
                // We've been told to quit or no button was pressed.
                exit(1);
            }
        } catch (std::exception& e) {
            const SDL_MessageBoxButtonData buttons[] = {
                /* .flags, .buttonid, .text */
                { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Continue" },
                { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, "Abort" },
            };
#if 0
            const SDL_MessageBoxColorScheme colorScheme = {
                { /* .colors (.r, .g, .b) */
                    /* [SDL_MESSAGEBOX_COLOR_BACKGROUND] */
                    { 255,   0,   0 },
                    /* [SDL_MESSAGEBOX_COLOR_TEXT] */
                    {   0, 255,   0 },
                    /* [SDL_MESSAGEBOX_COLOR_BUTTON_BORDER] */
                    { 255, 255,   0 },
                    /* [SDL_MESSAGEBOX_COLOR_BUTTON_BACKGROUND] */
                    {   0,   0, 255 },
                    /* [SDL_MESSAGEBOX_COLOR_BUTTON_SELECTED] */
                    { 255,   0, 255 }
                }
            };
#endif
            const SDL_MessageBoxData messageboxdata = {
                SDL_MESSAGEBOX_ERROR,                               // .flags
                NULL,                                               // .window
                this->infiles.size() > 0 ?
                 fileTitle.c_str() : sampleInv->title,              // .title
                e.what(),                                           // .message
                SDL_arraysize(buttons),                             // .numbuttons
                buttons,                                            // .buttons
                NULL //&colorScheme                                 // .colorScheme
            };
            int buttonid;
            if (!SDL_ShowMessageBox(&messageboxdata, &buttonid)) {
                SDL_Log("error displaying error message box");
                exit(1);
            }
            if (buttonid == 0) {
                // Continue
                dir == Direction::eForward ? ++sampleIndex : --sampleIndex;
            } else {
                // We've been told to quit or no button was pressed.
                exit(1);
            }
        }
    }
    prepared = true;
    setAppTitle(pCurSample->customizeTitle(this->infiles.size() > 0 ?
                                                            fileTitle.c_str()
                                                          : sampleInv->title));
}


void
VulkanLoadTests::onFPSUpdate()
{
    VulkanAppSDL::onFPSUpdate();
}

VulkanLoadTestSample*
VulkanLoadTests::showFile(const fileWithOpts& file)
{
    KTX_error_code ktxresult;
    ktxTexture* kTexture;
    ktxresult = ktxTexture_CreateFromNamedFile(file.name.c_str(),
                                        KTX_TEXTURE_CREATE_NO_FLAGS,
                                        &kTexture);
    if (KTX_SUCCESS != ktxresult) {
        std::stringstream message;

        message << "Creation of ktxTexture from \"" << file.name
                << "\" failed: " << ktxErrorString(ktxresult);
        throw std::runtime_error(message.str());
    }

    bool useTextureForMipmap = false;
    std::string args = "--external ";
    for (auto it = file.options.begin(); it != file.options.end(); it++) {
        if (it->compare("--use-texture-for-mipmap") == 0) {
            useTextureForMipmap = true;
        } else {
            args += *it + " ";
        }
    }

    VulkanLoadTestSample::PFN_create createViewer;
    VulkanLoadTestSample* pViewer;
    if (kTexture->numDimensions == 3)
       createViewer = Texture3d::create;
    else if (kTexture->isArray && kTexture->isCubemap) {
        // TODO: Add cubemap array app.
        std::stringstream message;
        message << "Display of cubemap array textures not yet implemented.";
        throw std::runtime_error(message.str());
    } else if (kTexture->isArray) {
        createViewer = TextureArray::create;
    } else if (kTexture->isCubemap) {
        createViewer = TextureCubemap::create;
    } else if (kTexture->numLevels > 1 && !useTextureForMipmap) {
        createViewer = TextureMipmap::create;
    } else {
        createViewer = Texture::create;
    }
    ktxTexture_Destroy(kTexture);

    // Escape any spaces in filename.
    args += std::regex_replace( file.name, std::regex(" "), "\\ " );
    pViewer = createViewer(vkctx, w_width, w_height, args.c_str(), sBasePath);
    return pViewer;
}

/* ------------------------------------------------------------------------ */

const VulkanLoadTests::sampleInvocation siSamples[] = {
    { Texture::create,
      "Desk_uastc_hdr4x4_zstd_15.ktx2",
      "KTX2: UASTC HDR 4x4 Compressed RGB,"
    },
    { Texture::create,
      "Desk_uastc_hdr6x6i.ktx2",
      "KTX2: UASTC HDR 6x6 Intermediate Compressed RGB,"
    },
    { Texture::create,
      "Iron_Bars_001_normal_blze.ktx2",
      "KTX2: ETC1S+BasisLZ Compressed XY Normal Map Mipmapped,"
    },
    { Texture::create,
      "Iron_Bars_001_normal_uastc_zstd_10.ktx2",
      "KTX2: UASTC+zstd Compressed XY Normal Map Mipmapped,"
    },
    { Texture::create,
      "--use-vma Iron_Bars_001_normal_uastc_zstd_10.ktx2",
      "KTX2: UASTC+zstd Compressed XY Normal Map Mipmapped Using VMA,"
    },
    { Texture::create,
      "--use-vma --guard-queue Iron_Bars_001_normal_uastc_zstd_10.ktx2",
      "KTX2: UASTC+zstd Compressed XY Normal Map Mipmapped Using VMA and Queue Guard,"
    },
    { Texture::create,
      "color_grid_zstd_5.ktx2",
      "KTX2: Zstd Compressed RGBA8 Non-mipmapped"
    },
    { Texture::create,
      "color_grid_uastc_zstd_5.ktx2",
      "KTX2: UASTC+zstd Compressed RGBA8 Non-mipmapped,"
    },
    { Texture::create,
      "color_grid_blze.ktx2",
      "KTX2: ETC1S+BasisLZ Compressed RGBA8 Non-mipmapped,"
    },
    { Texture::create,
      "kodim17_blze.ktx2",
      "KTX2 ETC1S+BasisLZ Compressed RGB Non-mipmapped,"
    },
    { Texture::create,
        "--qcolor 0.0,0.0,0.0 pattern_02_bc2.ktx2",
        "KTX2: BC2 (S3TC DXT3) Compressed 2D"
    },
    { Texture::create,
      "ktx_document_uastc_rdo_4_zstd_5.ktx2",
      "KTX2: UASTC+rdo+zstd Compressed RGBA8 Mipmapped,"
    },
    { Texture::create,
      "ktx_document_blze.ktx2",
      "KTX2: ETC1S+BasisLZ Compressed RGBA Mipmapped,"
    },
    { TextureMipmap::create,
      "r8g8b8a8_srgb_mip_blze.ktx2",
      // ETC1S encoder removed all-1 alpha from the rgba input.
      "KTX2: Transcode of ETC1S+BasisLZ Compressed RGB mipmapped"
    },
    { Texture3d::create,
      "r8g8b8a8_srgb_3d_7.ktx2",
      "KTX2: RGBA8 3d Texture, Depth == 7"
    },
    { TextureArray::create,
      "r8g8b8a8_srgb_array_7_mip.ktx2",
      "KTX2: RGBA8 Array Texture, Layers = 7"
    },
    { TextureCubemap::create,
      "cubemap_goldengate_uastc_rdo_4_zstd_5.ktx2",
      "KTX2: UASTC+rdo+zstd Compressed RGB Cube Map,"
    },
    { TextureCubemap::create,
      "--preload cubemap_goldengate_uastc_rdo_4_zstd_5.ktx2",
      "KTX2: UASTC+rdo+zstd Compressed RGB Cube Map from pre-loaded images,"
    },
    { TextureCubemap::create,
        "cubemap_yokohama_blze.ktx2",
        "KTX2: ETC1S+BasisLZ Compressed RGB Cube Map,"
    },
    { TextureCubemap::create,
        "--preload cubemap_yokohama_blze.ktx2",
        "KTX2: ETC1S+BasisLZ Compressed RGB Cube Map from pre-loaded images,"
    },
    { TextureCubemap::create,
        "skybox_zstd_22.ktx2",
        "KTX2: Zstd Compressed B10G11R11_UFLOAT Cube Map. Tests for correct blockSizeInBits after inflation"
    },
    { Texture::create,
      "alpha_complex_straight.ktx2",
      "KTX2: RGBA8 with Complex Alpha, Not Premultiplied."
    },
    { Texture::create,
      "alpha_complex_premultiplied.ktx2",
      "KTX2: RGBA8 with Complex Alpha, Premultiplied."
    },
    { Texture::create,
      "orient_down_metadata.ktx2",
      "KTX2: RGBA8 2D + KTXOrientation down"
    },
    { Texture::create,
      "orient_up_metadata.ktx2",
      "KTX2: RGBA8 2D + KTXOrientation up"
    },
    { Texture::create,
      "orient_down_metadata.ktx",
      "KTX1: RGB8 2D + KTXOrientation down"
    },
    { Texture::create,
      "orient_up_metadata.ktx",
      "KTX1: RGB8 2D + KTXOrientation up"
    },
    { Texture::create,
      "r8g8b8a8_srgb.ktx2",
      "KTX2: RGBA8 2D No KTXOrientation"
    },
    { Texture::create,
      "--general-layout r8g8b8a8_srgb.ktx2",
      "KTX2: RGBA8 2D No KTXOrientation, Using GENERAL Layout"
    },
    { Texture::create,
        "--linear-tiling r8g8b8a8_srgb.ktx2",
        "KTX2: RGBA8 2D No KTXOrientation, Using Linear Tiling"
    },
    { Texture::create,
      "etc2_rgb.ktx",
      "KTX1: ETC2 RGB8"
    },
    { Texture::create,
      "etc2_rgba8.ktx",
      "KTX1: ETC2 RGB8A8"
    },
    { Texture::create,
      "etc2_srgb.ktx",
      "KTX1: ETC2 sRGB8"
    },
    { Texture::create,
        "etc2_srgba8.ktx",
        "KTX1: ETC2 sRGB8a8"
    },
    { Texture::create,
        "--qcolor 0.0,0.0,0.0 pattern_02_bc2.ktx",
        "KTX1: BC2 (S3TC DXT3) Compressed 2D"
    },
    { TextureMipmap::create,
      "r8g8b8_unorm_amg.ktx",
      "KTX1: RGB8 + Auto Mipmap"
    },
    { TextureMipmap::create,
      "--linear-tiling r8g8b8_unorm_amg.ktx",
      "KTX1: RGB8 + Auto Mipmap using Linear Tiling"
    },
    { TextureMipmap::create,
      "metalplate_amg.ktx",
      "KTX1: RGBA8 2D + Auto Mipmap"
    },
    { TextureMipmap::create,
      "--linear-tiling metalplate_amg.ktx",
      "KTX1: RGBA8 2D + Auto Mipmap using Linear Tiling"
    },
    { TextureMipmap::create,
      "not4_r8g8b8_srgb.ktx",
      "KTX1: RGB8 2D, Row length not Multiple of 4"
    },
    { TextureMipmap::create,
      "--linear-tiling not4_r8g8b8_srgb.ktx",
      "KTX1: RGB8 2D, Row length not Multiple of 4 using Linear Tiling"
    },
    { TextureArray::create,
      "bc3_unorm_array_7.ktx",
      "KTX1: BC3 (S3TC DXT5) Compressed Texture Array"
    },
    { TextureArray::create,
      "--linear-tiling bc3_unorm_array_7.ktx",
      "KTX1: BC3 (S3TC DXT5) Compressed Texture Array using Linear Tiling"
    },
    { TextureArray::create,
        "astc_8x8_unorm_array_7.ktx",
        "KTX1: ASTC 8x8 Compressed Texture Array"
    },
    { TextureArray::create,
        "etc2_unorm_array_7.ktx",
        "KTX1: ETC2 Compressed Texture Array"
    },
#if 0
    { TexturedCube::create,
      "r8g8b8_unorm_amg.ktx",
      "KTX1: RGB8 + Auto Mipmap"
    },
    { TexturedCube::create,
      "r8g8b8_unorm_amg.ktx",
      "KTX1: RGB8 + Auto Mipmap"
    },
#endif
};

const uint32_t uNumSamples = sizeof(siSamples) / sizeof(VulkanLoadTests::sampleInvocation);

AppBaseSDL* theApp = new VulkanLoadTests(siSamples, uNumSamples,
                                     "KTX Loader Tests for Vulkan");
