#pragma once

#ifdef _MSC_VER
#pragma warning(disable : 4201)  // nameless struct/union
#endif

#include <cstdint>
#include <stdlib.h>
#include <math.h>
#include <assert.h>
#include <vector>
#include "common.hpp"

/*
 * set to write utrasmooth blocks mask to PNG. You need to add:
 *   ${KTX_ROOT_DIR}/external/lodepng/lodepng.h
 *   ${KTX_ROOT_DIR}/external/lodepng/lodepng.cpp
 * to bc7enc_rdo's CMakeLists' LIBKTX_MAIN_SRC.
 */
// #define DEBUG_RDO_ULTRASMOOTH (1)
// #define DEBUG_PRINT_STATS (1)

#if DEBUG_RDO_ULTRASMOOTH
#include "lodepng/lodepng.h"
#endif

#if DEBUG_PRINT_STATS /* set to print RDO stats */
#include <iostream>
#include <chrono>
#endif

namespace ert {
struct pixel_coord {
    uint16_t m_x, m_y;
    pixel_coord() {}
    pixel_coord(uint32_t x, uint32_t y) : m_x((uint16_t)x), m_y((uint16_t)y) {}
};

//
// https://www.johndcook.com/blog/standard_deviation/
// This class is for small numbers of integers, so precision shouldn't be an issue.
// This is also available at: basis_universal/example_transcoding/utils.h
//
class tracked_stat {
  public:
    tracked_stat() { clear(); }

    void clear() {
        m_num = 0;
        m_total = 0;
        m_total2 = 0;
    }

    void update(uint32_t val) {
        m_num++;
        m_total += val;
        m_total2 += val * val;
    }

    tracked_stat& operator+=(uint32_t val) {
        update(val);
        return *this;
    }

    uint32_t get_number_of_values() const { return m_num; }
    uint64_t get_total() const { return m_total; }
    uint64_t get_total2() const { return m_total2; }

    float get_mean() const { return m_num ? (float)m_total / m_num : 0.0f; };

    float get_variance() const {
        return m_num ? ((float)(m_num * m_total2 - m_total * m_total)) / (m_num * m_num) : 0.0f;
    }
    float get_std_dev() const { return m_num ? sqrtf((float)(m_num * m_total2 - m_total * m_total)) / m_num : 0.0f; }

    float get_sample_variance() const {
        return (m_num > 1) ? ((float)(m_num * m_total2 - m_total * m_total)) / (m_num * (m_num - 1)) : 0.0f;
    }
    float get_sample_std_dev() const { return (m_num > 1) ? sqrtf(get_sample_variance()) : 0.0f; }

  private:
    uint32_t m_num;
    uint64_t m_total;
    uint64_t m_total2;
};

struct reduce_entropy_params {
    // m_lambda: The post-processor tries to reduce distortion*smooth_block_scale + rate*lambda (rate is approximate LZ
    // bits and distortion is scaled MS error multiplied against the smooth block MSE weighting factor). Larger values
    // push the postprocessor towards optimizing more for lower rate, and smaller values more for distortion. 0=minimal
    // distortion.
    float m_lambda;

    // m_lookback_window_size: The number of bytes the encoder can look back from each block to find matches. The larger
    // this value, the slower the encoder but the higher the quality per LZ compressed bit.
    uint32_t m_lookback_window_size;

    // m_max_allowed_rms_increase_ratio: How much the RMS error of a block is allowed to increase before a trial is
    // rejected. 1.0=no increase allowed, 1.05=5% increase allowed, etc.
    float m_max_allowed_rms_increase_ratio;

    float m_max_smooth_block_std_dev;
    float m_smooth_block_max_mse_scale;

    uint32_t m_color_weights[4];

    bool m_try_two_matches;
    bool m_skip_zero_mse_blocks;

    reduce_entropy_params() { clear(); }

    void clear() {
        m_lookback_window_size = 128;
        m_lambda = 0.5f;
        m_max_allowed_rms_increase_ratio = 10.0f;
        m_max_smooth_block_std_dev = 18.0f;
        m_smooth_block_max_mse_scale = 10.0f;
        m_color_weights[0] = 1;
        m_color_weights[1] = 1;
        m_color_weights[2] = 1;
        m_color_weights[3] = 1;
        m_try_two_matches = true;
        m_skip_zero_mse_blocks = false;
    }
};

struct reduce_entropy_stats {
    uint32_t total_smooth_blocks;
    uint32_t total_second_matches;
};

typedef bool (*pUnpack_block_func)(const void* pBlock, color_rgba* pPixels, uint32_t block_index, void* pUser_data);
typedef void (*pExtract_block_func)(uint8_t* dst, const uint8_t* src, uint32_t x, uint32_t y, uint32_t width,
                                    uint32_t height, uint32_t nchannels /* stride */);

// BC7 entropy reduction transform with Deflate/LZMA/LZHAM optimizations
bool reduce_entropy(void* pBlocks, uint32_t num_blocks, uint32_t total_block_stride_in_bytes,
                    uint32_t block_size_to_optimize_in_bytes, uint32_t block_width, uint32_t block_height,
                    uint32_t num_comps, const color_rgba* pBlock_pixels, const reduce_entropy_params& params,
                    uint32_t& total_modified, pUnpack_block_func pUnpack_block_func, void* pUnpack_block_func_user_data,
                    reduce_entropy_stats& stats, const float* pBlock_mse_scales = nullptr);

inline uint32_t
get_clamped_index(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    return clamp<int>(x, 0, width - 1) + clamp<int>(y, 0, height - 1) * width;
}

float compute_block_max_std_dev(const color_rgba* pPixels, uint32_t block_width, uint32_t block_height,
                                uint32_t num_comps);

// See http://www.realtimerendering.com/resources/GraphicsGems/gems/SeedFill.c
uint32_t flood_fill(std::vector<color_rgba>& image, int x, int y, uint32_t width, uint32_t height, const color_rgba& c,
                    const color_rgba& b, std::vector<pixel_coord>* pSet_pixels);

#if DEBUG_RDO_ULTRASMOOTH
static bool
save_png(const char* pFilename, const std::vector<ert::color_rgba>& img, uint32_t width, uint32_t height) {
    std::vector<unsigned char> pixels;
    pixels.resize(width * height * 3);
    unsigned char* pDst = &pixels[0];
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++, pDst += 3) {
            pDst[0] = img[x + y * width].r;
            pDst[1] = img[x + y * width].g;
            pDst[2] = img[x + y * width].b;
        }
    return lodepng::encode(pFilename, pixels, width, height, LCT_RGB) == 0;
}
#endif

/**
 * @~English
 * @brief Compute MSE scales for ultrasmooth blocks (i.e., a large-enough set of blocks with very low std. dev).
 *
 * Adapted from bc7enc_rdo's compute_block_mse_scales function with minor changes:
 *  - use ert::color_rgba instead of color_quad_u8.
 *  - remove image_u8 dependency and use std::vector<ert::color_rgba> instead.
 *  - integrate mse adjustment based on smooth_block_max_mse_scale and lambda within the internal vs. doing this
 *    externally (as in bc7enc_rdo's case).
 *
 * @param[in] unpacked_img                pointer to unpacked image pixels.
 * @param[in] width                       width of input image.
 * @param[in] height                      height of input image.
 * @param[in] nchannels                   nchannels/components of input image (e.g., 4 for RGBA).
 * @param[in] smooth_block_max_mse_scale  MSE scale to define for ultrasmooth blocks
 * @param[in] lambda                      TODO
 * @param[in] pExtract_block_func         Function pointer to extract a given block of pixels (e.g., 4x4 block for
 *                                        BCn-compressed images). This should be able to extract blocks on the edge
 *                                        of the input image and imploy some strategy (e.g., clamp-to-edge) to fill
 *                                        missing pixels.
 *
 * @return      std::vector of MSE scales for ultrasmooth blocks and -1.0 for
 *              non-ultrasmooth blocks. Code downstream should check for
 *              negative values to filter out non-ultrasmooth blocks.
 */
template <int kBlockSize>
std::vector<float>
compute_block_rgb_mse_scales(const uint8_t* unpacked_img, uint32_t width, uint32_t height, uint32_t nchannels,
                             float smooth_block_max_mse_scale, float lambda, pExtract_block_func pExtract_block_func) {
    // don't be surprised if some stupid stuff happens if you supply
    // dimensions near UINT32_t; caller is assumed to provide reasonable inputs
    assert(unpacked_img);
    assert(width < 1u << 16 /* 65536 */);
    assert(height < 1u << 16 /* 65536 */);
    assert(nchannels == 3 || nchannels == 4);  // RGB or RGBA only!
    assert(pExtract_block_func);

    const uint32_t num_blocks_x = (width + kBlockSize - 1) / kBlockSize;
    const uint32_t num_blocks_y = (height + kBlockSize - 1) / kBlockSize;

    const float ULTRASMOOTH_BLOCK_STD_DEV_THRESHOLD = 2.9f;
    const float DARK_THRESHOLD = 13.0f;
    const float BRIGHT_THRESHOLD = 222.0f;
    const float ULTRAMOOTH_BLOCK_MSE_SCALE = 120.0f;
    const uint32_t ULTRASMOOTH_REGION_TOO_SMALL_THRESHOLD = 64;

    uint8_t rgb[kBlockSize * kBlockSize * 3]; /* only for RGB inputs */

#if DEBUG_PRINT_STATS
    auto start = std::chrono::high_resolution_clock::now();
#endif

    std::vector<color_rgba> ultrasmooth_blocks_vis(num_blocks_x * num_blocks_y);

    for (uint32_t by = 0; by < num_blocks_y; by++) {
        for (uint32_t bx = 0; bx < num_blocks_x; bx++) {
            color_rgba block_pixels[kBlockSize * kBlockSize];

            if (nchannels == 3) {
                // in this case (e.g, BC1 RGB), unpacked_img does not contain alpha but to keep everything simple, all
                // proceeding operations expect an RGBA block (not an RGB block) hence why we extract to intermediate
                // rgb block and not directly to  block_pixels
                pExtract_block_func(rgb, unpacked_img, bx * kBlockSize, by * kBlockSize, width, height, nchannels);
                for (int i = 0; i < kBlockSize * kBlockSize; ++i) {
                    block_pixels[i].r() = rgb[i * 3];
                    block_pixels[i].g() = rgb[i * 3 + 1];
                    block_pixels[i].b() = rgb[i * 3 + 2];
                    block_pixels[i].a() = 255u;
                }
            } else /* nchannels == 4 */ {
                pExtract_block_func(&block_pixels[0].r(), unpacked_img, bx * kBlockSize, by * kBlockSize, width, height,
                                    nchannels);
            }

            tracked_stat y_stats;
            for (uint32_t y = 0; y < kBlockSize; y++)
                for (uint32_t x = 0; x < kBlockSize; x++) {
                    int l = block_pixels[x + y * kBlockSize].get_709_luma();
                    y_stats.update(l);
                }

            float max_std_dev =
                compute_block_max_std_dev(block_pixels, kBlockSize, kBlockSize, 3 /* RGB: don't care about alpha */);
            float yl = max_std_dev / ULTRASMOOTH_BLOCK_STD_DEV_THRESHOLD;

            yl = clamp(yl, 0.0f, 1.0f);
            yl *= yl;

            float y_avg = y_stats.get_mean();
            if ((y_avg < DARK_THRESHOLD) || (y_avg >= BRIGHT_THRESHOLD)) yl = 1.0f;
            int k = std::min<int>((int)(yl * 255.0f + .5f), 255);

            ultrasmooth_blocks_vis[bx + by * num_blocks_x] = color_rgba(k, 255);
        }
    }

    // Propagate blocks that are certainly non-ultra-smooth (i.e., 255) to their
    // surrounding 3 x 3 blocks regions.
    for (int pass = 0; pass < 1; pass++) {
        std::vector<color_rgba> next_vis(ultrasmooth_blocks_vis);
        for (int y = 0; y < (int)num_blocks_y; y++) {
            for (int x = 0; x < (int)num_blocks_x; x++) {
                int m = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        auto c_idx = get_clamped_index(x + dx, y + dy, num_blocks_x, num_blocks_y);
                        if (ultrasmooth_blocks_vis[c_idx].r() == 255) m = std::max<int>(m, 255);
                    }
                next_vis[x + y * num_blocks_x].set((uint8_t)m, 255);
            }  // x blocks
        }  // y blocks
        ultrasmooth_blocks_vis.swap(next_vis);
    }

#if DEBUG_RDO_ULTRASMOOTH
    save_png("ultrasmooth_block_mask_sharp_pre_propagation.png", ultrasmooth_blocks_vis, num_blocks_x, num_blocks_y);
#endif

    // Smooth out/further propagate blocks that are certainly
    // non-ultra smooth (i.e., 255) to their surrounding.
    // The difference here is that we are doing propagation 32 times based on
    // whether the number of surrounding (delta = +-1)
    // certainly-non-ultra-smooth blocks is >= 5 (half of 9 == 3 x 3) blocks
    for (uint32_t pass = 0; pass < 32; pass++) {
        std::vector<color_rgba> next_vis(ultrasmooth_blocks_vis);
        for (int y = 0; y < (int)num_blocks_y; y++) {
            for (int x = 0; x < (int)num_blocks_x; x++) {
                // auto c_idx = get_clamped_index(x, y, num_blocks_x, num_blocks_y);
                if (ultrasmooth_blocks_vis[x + y * num_blocks_x].r() < 255) {
                    int m = 0;
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            auto c_idx = get_clamped_index(x + dx, y + dy, num_blocks_x, num_blocks_y);
                            if (ultrasmooth_blocks_vis[c_idx].r() == 255) m++;
                        }

                    if (m >= 5) next_vis[x + y * num_blocks_x].set(255);
                }
            }
        }
        ultrasmooth_blocks_vis.swap(next_vis);
    }

    std::vector<color_rgba> orig_ultrasmooth_blocks_vis(ultrasmooth_blocks_vis);

#if DEBUG_RDO_ULTRASMOOTH
    save_png("ultrasmooth_block_mask_pre_filter.png", orig_ultrasmooth_blocks_vis, num_blocks_x, num_blocks_y);
#endif

    // filter (still have not understood this in detail)
    for (uint32_t by = 0; by < num_blocks_y; by++) {
        for (uint32_t bx = 0; bx < num_blocks_x; bx++) {
            const bool is_ultrasmooth = ultrasmooth_blocks_vis[bx + by * num_blocks_x].r() == 0;
            if (!is_ultrasmooth) continue;

            std::vector<pixel_coord> filled_pixels;
            filled_pixels.reserve(256);

            uint32_t total_set_pixels =
                flood_fill(ultrasmooth_blocks_vis, bx, by, num_blocks_x, num_blocks_y, color_rgba(255, 255, 255, 255),
                           color_rgba(0, 0, 0, 255), &filled_pixels);

            if (total_set_pixels < ULTRASMOOTH_REGION_TOO_SMALL_THRESHOLD) {
                for (uint32_t i = 0; i < filled_pixels.size(); i++)
                    orig_ultrasmooth_blocks_vis[filled_pixels[i].m_x + filled_pixels[i].m_y * num_blocks_x] =
                        color_rgba(255, 255, 255, 255);
            }

        }  // bx
    }  // by

#if DEBUG_RDO_ULTRASMOOTH
    save_png("ultrasmooth_block_mask_post_filter.png", orig_ultrasmooth_blocks_vis, num_blocks_x, num_blocks_y);
#endif

    std::vector<float> block_mse_scales(num_blocks_x * num_blocks_y, -1.0f);

#if DEBUG_PRINT_STATS
    uint32_t total_ultrasmooth_blocks = 0;
#endif
    for (uint32_t by = 0; by < num_blocks_y; by++) {
        for (uint32_t bx = 0; bx < num_blocks_x; bx++) {
            const bool is_ultrasmooth = orig_ultrasmooth_blocks_vis[bx + by * num_blocks_x].r() == 0;
            float& s = block_mse_scales[bx + by * num_blocks_x];
            if (is_ultrasmooth) {
                s = ULTRAMOOTH_BLOCK_MSE_SCALE;
                s = std::max(smooth_block_max_mse_scale, s * std::min(lambda, 3.0f));
#if DEBUG_PRINT_STATS
                ++total_ultrasmooth_blocks;
#endif
            }
        }
    }
#if DEBUG_PRINT_STATS
    auto finish = std::chrono::high_resolution_clock::now();
    const auto total_ultrasmooth_time = std::chrono::duration_cast<std::chrono::milliseconds>(finish - start).count();
    std::cout << "total nbr ultra smooth blocks (%): "
              << (100.0f * total_ultrasmooth_blocks) / (num_blocks_x * num_blocks_y) << '\n';
    std::cout << "total ultra smooth blocks MSE scales generation time (s): " << total_ultrasmooth_time / 1000.0f
              << '\n';
#endif
    return block_mse_scales;
}

}  // namespace ert
