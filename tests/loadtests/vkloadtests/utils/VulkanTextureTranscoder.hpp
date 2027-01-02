/* -*- tab-width: 4; -*- */
/* vi: set sw=2 ts=4 expandtab: */

/*
 * Copyright 2017-2020 Mark Callow.
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <ktx.h>
#include <KHR/khr_df.h>
#include <vulkan/vulkan.hpp>

#include "VulkanContext.h"

class TextureTranscoder {
  public:
    TextureTranscoder(VulkanContext& vkctx) : vkctx(vkctx) {
        if (vkctx.gpuFeatures.textureCompressionASTC_LDR)
            defaultLDRTf = KTX_TTF_ASTC_4x4_RGBA;
        else if (vkctx.gpuFeatures.textureCompressionETC2)
            defaultLDRTf = KTX_TTF_ETC;
        else if (vkctx.gpuFeatures.textureCompressionBC)
            defaultLDRTf = KTX_TTF_BC1_OR_3;
        else if (vkctx.enabledDeviceExtensions.pvrtc) {
            defaultLDRTf = KTX_TTF_PVRTC2_4_RGBA;
        } else {
            std::stringstream message;

            message << "Vulkan implementation does not support any available LDR transcode target.";
            throw std::runtime_error(message.str());
        }
        if (vkctx.gpuFeatureAstcHdr)
            defaultHDRTf = KTX_TTF_ASTC_HDR_4x4_RGBA;
        else if (vkctx.gpuFeatures.textureCompressionBC)
            defaultHDRTf = KTX_TTF_BC6HU_RGB;
    }

    void transcode(ktxTexture2* kTexture,
                   ktx_transcode_fmt_e otf = KTX_TTF_NOSELECTION,
                   vk::ComponentMapping* pSwizzle = nullptr) {
        KTX_error_code ktxresult;
        ktx_transcode_fmt_e tf = KTX_TTF_NOSELECTION;;
        if (otf != KTX_TTF_NOSELECTION) {
            tf = otf;
        } else {
            khr_df_model_e colorModel = ktxTexture2_GetColorModel_e(kTexture);
            if (colorModel == KHR_DF_MODEL_UASTC
                && vkctx.gpuFeatures.textureCompressionASTC_LDR) {
                tf = KTX_TTF_ASTC_4x4_RGBA;
            } else if (colorModel == KHR_DF_MODEL_ETC1S
                       && vkctx.gpuFeatures.textureCompressionETC2) {
                tf = KTX_TTF_ETC;
            } else if (colorModel == KHR_DF_MODEL_UASTC_HDR_4x4
                       && vkctx.gpuFeatureAstcHdr) {
                tf = KTX_TTF_ASTC_HDR_4x4_RGBA;
            } else if (colorModel == KHR_DF_MODEL_UASTC_HDR_6x6
                       && vkctx.gpuFeatureAstcHdr) {
                tf = KTX_TTF_ASTC_HDR_6x6_RGBA;
            } else if (colorModel == KHR_DF_MODEL_UASTC_HDR_4x4
                    || colorModel == KHR_DF_MODEL_UASTC_HDR_6x6) {
                tf = defaultHDRTf;
            } else {
                tf = defaultLDRTf;
            }

            bool separateRG = false;
            if (colorModel == KHR_DF_MODEL_UASTC) {
                uint32_t channelId = KHR_DFDSVAL(kTexture->pDfd + 1, 0, CHANNELID);
                if (channelId == KHR_DF_CHANNEL_UASTC_LDR_4x4_RRRG) {
                    separateRG = true;
                }
            } else if (colorModel == KHR_DF_MODEL_ETC1S) {
                uint32_t* BDB = kTexture->pDfd + 1;
                uint32_t sampleCount = KHR_DFDSAMPLECOUNT(BDB);
                if (sampleCount == 2) {
                    uint32_t channelId1 = KHR_DFDSVAL(BDB, 0, CHANNELID);
                    uint32_t channelId2 = KHR_DFDSVAL(BDB, 1, CHANNELID);
                    if (channelId1 == KHR_DF_CHANNEL_ETC1S_RRR
                        && channelId2 == KHR_DF_CHANNEL_ETC1S_GGG) {
                        separateRG = true;
                    }
                 }
            }
            if (separateRG) {
#define TEST_SWIZZLE 0
                if (!TEST_SWIZZLE && vkctx.gpuFeatures.textureCompressionBC) {
                    tf = KTX_TTF_BC5_RG;
                } else {
                    // Use the previously selected transcode target. A swizzle
                    // is needed as G is in the alpha channel.
                    pSwizzle->r = vk::ComponentSwizzle::eR;
                    pSwizzle->g = vk::ComponentSwizzle::eA;
                    pSwizzle->b = vk::ComponentSwizzle::eZero;
                    pSwizzle->a = vk::ComponentSwizzle::eOne;
                }
            }
        }

        ktxresult = ktxTexture2_TranscodeBasis(kTexture, tf, 0);
        if (KTX_SUCCESS != ktxresult) {
            std::stringstream message;

            message << "Transcoding of ktxTexture2 to "
                    << ktxTranscodeFormatString(tf) << " failed: "
                    << ktxErrorString(ktxresult);
            throw std::runtime_error(message.str());
        }
    }

  protected:
    ktx_transcode_fmt_e defaultLDRTf;
    ktx_transcode_fmt_e defaultHDRTf;
    VulkanContext& vkctx;
};
