#include "photon_pw0_analyzer.h"

#include <algorithm>
#include <cmath>

namespace esphome {
namespace photon_pw0_analyzer {

float PhotonPW0Analyzer::get_total_cured_pixel_mm() {
  if (!this->is_ready() || this->layer_records_.empty()) return 0.0f;
  double total = 0.0;
  for (const auto &record : this->layer_records_) {
    float h = record.layer_height_mm;
    if (!std::isfinite(h) || h <= 0.0f) h = this->layer_height_mm_;
    if (!std::isfinite(h) || h <= 0.0f) continue;
    total += static_cast<double>(record.white_pixels) * static_cast<double>(h);
  }
  return static_cast<float>(total);
}

float PhotonPW0Analyzer::get_cured_pixel_mm_for_layers(uint32_t one_based_layers) {
  if (!this->is_ready() || this->layer_records_.empty() || one_based_layers == 0U) return 0.0f;
  const uint32_t count = std::min<uint32_t>(
      one_based_layers, static_cast<uint32_t>(this->layer_records_.size()));
  double total = 0.0;
  for (uint32_t i = 0; i < count; i++) {
    const auto &record = this->layer_records_[i];
    float h = record.layer_height_mm;
    if (!std::isfinite(h) || h <= 0.0f) h = this->layer_height_mm_;
    if (!std::isfinite(h) || h <= 0.0f) continue;
    total += static_cast<double>(record.white_pixels) * static_cast<double>(h);
  }
  return static_cast<float>(total);
}

}  // namespace photon_pw0_analyzer
}  // namespace esphome
