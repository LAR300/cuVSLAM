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

#pragma once

#include <vector>

#include "enhancement/image_enhancer.h"

namespace cuvslam::enhancement {

/// CPU-based underwater image enhancement pipeline.
///
/// Pipeline stages (applied in order):
///   1. Gray-world white balance  — compensates red/green channel attenuation.
///   2. CLAHE on L channel (LAB)  — local contrast without colour bleeding.
///   3. Unsharp mask              — sharpens edges for better keypoint repeatability.
///
/// For MONO8 input only stages 2 (CLAHE directly) and 3 are applied.
class UnderwaterEnhancerCPU : public IImageEnhancer {
public:
  struct Settings {
    // CLAHE
    int clahe_tile_cols = 8;     ///< Number of tile columns
    int clahe_tile_rows = 8;     ///< Number of tile rows
    float clahe_clip_limit = 2.0f;  ///< Contrast clip limit (multiplier over uniform distribution)

    // Unsharp mask
    float unsharp_sigma = 1.0f;  ///< Gaussian kernel sigma
    float unsharp_amount = 0.5f; ///< Sharpening strength (0 = none, 1 = full)
  };

  explicit UnderwaterEnhancerCPU(const Settings& settings = Settings{});

  void enhance(ImageSource& source, const ImageShape& shape) override;

private:
  Settings settings_;
  std::vector<uint8_t> buffer_;  ///< Internal buffer for the enhanced image

  // --- Stage 1: Gray-world white balance (RGB only) ---
  void gray_world_white_balance(uint8_t* rgb, int width, int height);

  // --- Stage 2: CLAHE ---
  // For RGB: converts to LAB, applies CLAHE on L, converts back.
  // For MONO: applies CLAHE directly.
  void clahe_rgb(uint8_t* rgb, int width, int height);
  void clahe_mono(uint8_t* mono, int width, int height);
  void clahe_channel(uint8_t* channel, int width, int height, int stride, int offset);

  // --- Stage 3: Unsharp mask ---
  void unsharp_mask(uint8_t* data, int width, int height, int channels);

  // --- Colour space helpers ---
  static void rgb_to_lab(uint8_t r, uint8_t g, uint8_t b, float& L, float& a, float& lab_b);
  static void lab_to_rgb(float L, float a, float lab_b, uint8_t& r, uint8_t& g, uint8_t& b);
};

}  // namespace cuvslam::enhancement
