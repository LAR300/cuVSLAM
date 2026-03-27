/*
 * Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
 *
 * NVIDIA software released under the NVIDIA Community License is intended to be used to enable
 * the further development of AI and robotics technologies. Such software has been designed, tested,
 * and optimized for use with NVIDIA hardware, and this License grants permission to use the software
 * solely with such hardware.
 * Subject to the terms of this License, NVIDIA confirms that you are free to commercially use,
 * modify, and distribute the software with NVIDIA hardware. NVIDIA does not claim ownership of any
 * outputs generated using the software or derivative works thereof. Any code contributions that you
 * share with NVIDIA are licensed to NVIDIA as feedback under this License and may be incorporated
 * in future releases without notice or attribution.
 * By using, reproducing, modifying, distributing, performing, or displaying any portion or element
 * of the software or derivative works thereof, you agree to be bound by this License.
 */

#include "enhancement/image_enhancer_cpu.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <numeric>

namespace cuvslam::enhancement {

UnderwaterEnhancerCPU::UnderwaterEnhancerCPU(const Settings& settings) : settings_(settings) {}

void UnderwaterEnhancerCPU::enhance(ImageSource& source, const ImageShape& shape) {
  // Only process CPU, U8 images
  if (source.memory_type != ImageSource::Host || source.type != ImageSource::U8 || source.data == nullptr) {
    return;
  }

  const int w = shape.width;
  const int h = shape.height;
  const bool is_rgb = (source.image_encoding == ImageEncoding::RGB8);
  const int channels = is_rgb ? 3 : 1;
  const size_t total_bytes = static_cast<size_t>(w) * h * channels;

  // Copy input into owned buffer
  buffer_.resize(total_bytes);
  std::memcpy(buffer_.data(), source.data, total_bytes);

  if (is_rgb) {
    // Stage 1: Gray-world white balance
    gray_world_white_balance(buffer_.data(), w, h);
    // Stage 2: CLAHE on L channel in LAB space
    clahe_rgb(buffer_.data(), w, h);
  } else {
    // Stage 2: CLAHE directly on grayscale
    clahe_mono(buffer_.data(), w, h);
  }

  // Stage 3: Unsharp mask
  unsharp_mask(buffer_.data(), w, h, channels);

  // Redirect source to our internal buffer
  source.data = buffer_.data();
}

// =====================================================================================
// Stage 1: Gray-world white balance
// =====================================================================================

void UnderwaterEnhancerCPU::gray_world_white_balance(uint8_t* rgb, int width, int height) {
  const size_t n = static_cast<size_t>(width) * height;
  if (n == 0) return;

  double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0;
  for (size_t i = 0; i < n; ++i) {
    sum_r += rgb[i * 3 + 0];
    sum_g += rgb[i * 3 + 1];
    sum_b += rgb[i * 3 + 2];
  }

  const double mean_r = sum_r / static_cast<double>(n);
  const double mean_g = sum_g / static_cast<double>(n);
  const double mean_b = sum_b / static_cast<double>(n);
  const double gray = (mean_r + mean_g + mean_b) / 3.0;

  // Avoid division by zero — if a channel is completely dark, leave it
  const double scale_r = (mean_r > 1.0) ? gray / mean_r : 1.0;
  const double scale_g = (mean_g > 1.0) ? gray / mean_g : 1.0;
  const double scale_b = (mean_b > 1.0) ? gray / mean_b : 1.0;

  for (size_t i = 0; i < n; ++i) {
    rgb[i * 3 + 0] = static_cast<uint8_t>(std::min(255.0, rgb[i * 3 + 0] * scale_r + 0.5));
    rgb[i * 3 + 1] = static_cast<uint8_t>(std::min(255.0, rgb[i * 3 + 1] * scale_g + 0.5));
    rgb[i * 3 + 2] = static_cast<uint8_t>(std::min(255.0, rgb[i * 3 + 2] * scale_b + 0.5));
  }
}

// =====================================================================================
// Stage 2: CLAHE (Contrast Limited Adaptive Histogram Equalization)
// =====================================================================================

void UnderwaterEnhancerCPU::clahe_channel(uint8_t* channel, int width, int height, int stride, int offset) {
  // channel[y * stride + offset] accesses the target channel for pixel (x=offset/stride_idx, y)
  // For interleaved RGB: stride=3, offset=0/1/2
  // For planar/mono:     stride=1, offset=0 (called with stride=1 for mono)

  const int tile_cols = settings_.clahe_tile_cols;
  const int tile_rows = settings_.clahe_tile_rows;
  const float clip_limit = settings_.clahe_clip_limit;
  constexpr int BINS = 256;

  // Tile dimensions (may not divide evenly)
  const int tile_w = width / tile_cols;
  const int tile_h = height / tile_rows;
  if (tile_w == 0 || tile_h == 0) return;

  // Compute LUT (CDF mapping) for each tile
  // luts[row][col][bin] = mapped intensity
  std::vector<std::vector<std::vector<uint8_t>>> luts(tile_rows, std::vector<std::vector<uint8_t>>(tile_cols, std::vector<uint8_t>(BINS)));

  for (int tr = 0; tr < tile_rows; ++tr) {
    for (int tc = 0; tc < tile_cols; ++tc) {
      const int x0 = tc * tile_w;
      const int y0 = tr * tile_h;
      const int x1 = (tc == tile_cols - 1) ? width : x0 + tile_w;
      const int y1 = (tr == tile_rows - 1) ? height : y0 + tile_h;
      const int tile_pixels = (x1 - x0) * (y1 - y0);

      // Build histogram
      int hist[BINS] = {};
      for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
          const uint8_t val = channel[(y * width + x) * stride + offset];
          hist[val]++;
        }
      }

      // Clip histogram
      const int clip_count = static_cast<int>(clip_limit * tile_pixels / BINS);
      int excess = 0;
      for (int i = 0; i < BINS; ++i) {
        if (hist[i] > clip_count) {
          excess += hist[i] - clip_count;
          hist[i] = clip_count;
        }
      }
      // Redistribute excess equally
      const int bonus = excess / BINS;
      const int residual = excess % BINS;
      for (int i = 0; i < BINS; ++i) {
        hist[i] += bonus + (i < residual ? 1 : 0);
      }

      // Build CDF -> LUT
      int cdf = 0;
      for (int i = 0; i < BINS; ++i) {
        cdf += hist[i];
        luts[tr][tc][i] = static_cast<uint8_t>(std::min(255, (cdf * 255) / tile_pixels));
      }
    }
  }

  // Bilinear interpolation between tile LUTs for smooth result
  for (int y = 0; y < height; ++y) {
    // Determine the two vertical tile centres this row falls between
    const float fy = (static_cast<float>(y) / tile_h) - 0.5f;
    int tr0 = static_cast<int>(std::floor(fy));
    int tr1 = tr0 + 1;
    const float wy = fy - tr0;  // weight for tr1
    tr0 = std::clamp(tr0, 0, tile_rows - 1);
    tr1 = std::clamp(tr1, 0, tile_rows - 1);

    for (int x = 0; x < width; ++x) {
      const float fx = (static_cast<float>(x) / tile_w) - 0.5f;
      int tc0 = static_cast<int>(std::floor(fx));
      int tc1 = tc0 + 1;
      const float wx = fx - tc0;
      tc0 = std::clamp(tc0, 0, tile_cols - 1);
      tc1 = std::clamp(tc1, 0, tile_cols - 1);

      const uint8_t val = channel[(y * width + x) * stride + offset];

      // Bilinear interpolation of the four surrounding tile LUTs
      const float v00 = luts[tr0][tc0][val];
      const float v01 = luts[tr0][tc1][val];
      const float v10 = luts[tr1][tc0][val];
      const float v11 = luts[tr1][tc1][val];
      const float top = v00 + wx * (v01 - v00);
      const float bot = v10 + wx * (v11 - v10);
      const float result = top + wy * (bot - top);

      channel[(y * width + x) * stride + offset] = static_cast<uint8_t>(std::clamp(result + 0.5f, 0.0f, 255.0f));
    }
  }
}

void UnderwaterEnhancerCPU::clahe_mono(uint8_t* mono, int width, int height) {
  clahe_channel(mono, width, height, /*stride=*/1, /*offset=*/0);
}

void UnderwaterEnhancerCPU::clahe_rgb(uint8_t* rgb, int width, int height) {
  const size_t n = static_cast<size_t>(width) * height;

  // Convert RGB to LAB, store L as uint8 for CLAHE
  std::vector<float> L_f(n), a_f(n), b_f(n);
  for (size_t i = 0; i < n; ++i) {
    rgb_to_lab(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2], L_f[i], a_f[i], b_f[i]);
  }

  // Map L (0..100) to uint8 (0..255) for CLAHE
  std::vector<uint8_t> L_u8(n);
  for (size_t i = 0; i < n; ++i) {
    L_u8[i] = static_cast<uint8_t>(std::clamp(L_f[i] * 2.55f + 0.5f, 0.0f, 255.0f));
  }

  // Apply CLAHE on the L channel (treated as mono)
  clahe_channel(L_u8.data(), width, height, 1, 0);

  // Map back to float L and convert LAB -> RGB
  for (size_t i = 0; i < n; ++i) {
    L_f[i] = L_u8[i] / 2.55f;
    lab_to_rgb(L_f[i], a_f[i], b_f[i], rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
  }
}

// =====================================================================================
// Stage 3: Unsharp mask
// =====================================================================================

void UnderwaterEnhancerCPU::unsharp_mask(uint8_t* data, int width, int height, int channels) {
  const float sigma = settings_.unsharp_sigma;
  const float amount = settings_.unsharp_amount;
  if (amount <= 0.0f || sigma <= 0.0f) return;

  const size_t total = static_cast<size_t>(width) * height * channels;

  // Build 1D Gaussian kernel
  const int radius = static_cast<int>(std::ceil(sigma * 3.0f));
  const int ksize = 2 * radius + 1;
  std::vector<float> kernel(ksize);
  float ksum = 0.0f;
  for (int i = 0; i < ksize; ++i) {
    const float d = static_cast<float>(i - radius);
    kernel[i] = std::exp(-0.5f * d * d / (sigma * sigma));
    ksum += kernel[i];
  }
  for (int i = 0; i < ksize; ++i) kernel[i] /= ksum;

  // Separable Gaussian blur: horizontal pass -> vertical pass
  std::vector<float> temp(total);
  std::vector<float> blurred(total);

  // Horizontal pass
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      for (int c = 0; c < channels; ++c) {
        float sum = 0.0f;
        for (int k = -radius; k <= radius; ++k) {
          const int sx = std::clamp(x + k, 0, width - 1);
          sum += data[(y * width + sx) * channels + c] * kernel[k + radius];
        }
        temp[(y * width + x) * channels + c] = sum;
      }
    }
  }

  // Vertical pass
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      for (int c = 0; c < channels; ++c) {
        float sum = 0.0f;
        for (int k = -radius; k <= radius; ++k) {
          const int sy = std::clamp(y + k, 0, height - 1);
          sum += temp[(sy * width + x) * channels + c] * kernel[k + radius];
        }
        blurred[(y * width + x) * channels + c] = sum;
      }
    }
  }

  // Sharpened = original + amount * (original - blurred)
  for (size_t i = 0; i < total; ++i) {
    const float orig = static_cast<float>(data[i]);
    const float sharp = orig + amount * (orig - blurred[i]);
    data[i] = static_cast<uint8_t>(std::clamp(sharp + 0.5f, 0.0f, 255.0f));
  }
}

// =====================================================================================
// Colour space conversions: sRGB <-> CIE LAB (D65 illuminant)
// =====================================================================================

namespace {

// sRGB gamma → linear
inline float srgb_to_linear(float c) {
  return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// linear → sRGB gamma
inline float linear_to_srgb(float c) {
  return (c <= 0.0031308f) ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// CIE LAB helper
inline float lab_f(float t) {
  constexpr float delta = 6.0f / 29.0f;
  return (t > delta * delta * delta) ? std::cbrt(t) : t / (3.0f * delta * delta) + 4.0f / 29.0f;
}

// Inverse CIE LAB helper
inline float lab_f_inv(float t) {
  constexpr float delta = 6.0f / 29.0f;
  return (t > delta) ? t * t * t : 3.0f * delta * delta * (t - 4.0f / 29.0f);
}

}  // namespace

void UnderwaterEnhancerCPU::rgb_to_lab(uint8_t r, uint8_t g, uint8_t b, float& L, float& a, float& lab_b) {
  // sRGB [0,255] -> linear [0,1]
  const float rl = srgb_to_linear(r / 255.0f);
  const float gl = srgb_to_linear(g / 255.0f);
  const float bl = srgb_to_linear(b / 255.0f);

  // Linear RGB -> XYZ (D65 reference white)
  const float x = 0.4124564f * rl + 0.3575761f * gl + 0.1804375f * bl;
  const float y = 0.2126729f * rl + 0.7151522f * gl + 0.0721750f * bl;
  const float z = 0.0193339f * rl + 0.1191920f * gl + 0.9503041f * bl;

  // D65 white point
  constexpr float Xn = 0.95047f, Yn = 1.00000f, Zn = 1.08883f;

  const float fx = lab_f(x / Xn);
  const float fy = lab_f(y / Yn);
  const float fz = lab_f(z / Zn);

  L = 116.0f * fy - 16.0f;       // [0, 100]
  a = 500.0f * (fx - fy);         // ~ [-128, 127]
  lab_b = 200.0f * (fy - fz);     // ~ [-128, 127]
}

void UnderwaterEnhancerCPU::lab_to_rgb(float L, float a, float lab_b, uint8_t& r, uint8_t& g, uint8_t& b) {
  constexpr float Xn = 0.95047f, Yn = 1.00000f, Zn = 1.08883f;

  const float fy = (L + 16.0f) / 116.0f;
  const float fx = a / 500.0f + fy;
  const float fz = fy - lab_b / 200.0f;

  const float x = Xn * lab_f_inv(fx);
  const float y = Yn * lab_f_inv(fy);
  const float z = Zn * lab_f_inv(fz);

  // XYZ -> linear RGB
  float rl =  3.2404542f * x - 1.5371385f * y - 0.4985314f * z;
  float gl = -0.9692660f * x + 1.8760108f * y + 0.0415560f * z;
  float bl =  0.0556434f * x - 0.2040259f * y + 1.0572252f * z;

  // linear -> sRGB gamma -> [0, 255]
  r = static_cast<uint8_t>(std::clamp(linear_to_srgb(rl) * 255.0f + 0.5f, 0.0f, 255.0f));
  g = static_cast<uint8_t>(std::clamp(linear_to_srgb(gl) * 255.0f + 0.5f, 0.0f, 255.0f));
  b = static_cast<uint8_t>(std::clamp(linear_to_srgb(bl) * 255.0f + 0.5f, 0.0f, 255.0f));
}

}  // namespace cuvslam::enhancement
