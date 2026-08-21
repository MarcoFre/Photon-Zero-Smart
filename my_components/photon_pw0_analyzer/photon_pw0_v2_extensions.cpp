#include "photon_pw0_analyzer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cstring>
#include <vector>

#include "esp_heap_caps.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_pw0_analyzer {

static const char *const TAG_V2 = "photon_pw0_v2";
static constexpr size_t FILEMARK_SIZE = 48U;
static constexpr size_t SECTION_HEADER_SIZE = 16U;
static constexpr size_t PREVIEW_META_SIZE = 28U;
static constexpr size_t PREVIEW_HEADER_SIZE = SECTION_HEADER_SIZE + PREVIEW_META_SIZE;
static constexpr uint32_t MAX_PREVIEW_DIMENSION = 2048U;

static void *alloc_prefer_psram_(size_t bytes) {
  if (bytes == 0U) return nullptr;
  void *ptr = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ptr == nullptr) ptr = heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
  return ptr;
}

static bool read_exact_(FILE *file, void *buffer, size_t size) {
  return file != nullptr && size > 0U && fread(buffer, 1, size, file) == size;
}

static bool valid_filemark_(const uint8_t *data) {
  static constexpr char MARK[] = "ANYCUBIC";
  return data != nullptr && memcmp(data, MARK, sizeof(MARK) - 1U) == 0;
}

void PhotonPW0Analyzer::clear_preview_cache_() {
  if (this->preview_rgb565_ != nullptr) {
    heap_caps_free(this->preview_rgb565_);
    this->preview_rgb565_ = nullptr;
  }
  this->preview_width_ = 0U;
  this->preview_height_ = 0U;
  this->preview_file_path_.clear();
  this->preview_file_mtime_ = 0U;
  this->preview_load_failed_ = false;
}

bool PhotonPW0Analyzer::is_preview_ready() {
  if (!this->is_ready() || this->active_file_path_.empty()) return false;
  const bool same_file = this->preview_file_path_ == this->active_file_path_ &&
                         this->preview_file_mtime_ == this->active_file_mtime_;
  if (same_file && this->preview_rgb565_ != nullptr &&
      this->preview_width_ > 0U && this->preview_height_ > 0U) return true;
  if (same_file && this->preview_load_failed_) return false;
  return this->load_preview_();
}

bool PhotonPW0Analyzer::load_preview_() {
  if (this->sd_card_ == nullptr || !this->sd_card_->is_mounted() ||
      this->active_file_path_.empty()) return false;

  const bool same_file = this->preview_file_path_ == this->active_file_path_ &&
                         this->preview_file_mtime_ == this->active_file_mtime_;
  if (!same_file) this->clear_preview_cache_();
  if (!this->sd_card_->try_lock()) return false;

  FILE *file = fopen(this->active_file_path_.c_str(), "rb");
  if (file == nullptr) {
    this->sd_card_->unlock();
    return false;
  }

  bool ok = false;
  std::array<uint8_t, FILEMARK_SIZE> filemark{};
  std::array<uint8_t, PREVIEW_HEADER_SIZE> preview_header{};
  uint16_t *new_pixels = nullptr;

  do {
    if (!read_exact_(file, filemark.data(), filemark.size()) || !valid_filemark_(filemark.data())) break;
    const uint32_t preview_addr = read_u32_le_(filemark.data() + 28U);
    if (preview_addr < FILEMARK_SIZE ||
        (this->active_file_size_ > 0U && preview_addr >= this->active_file_size_)) break;
    if (fseek(file, static_cast<long>(preview_addr), SEEK_SET) != 0 ||
        !read_exact_(file, preview_header.data(), preview_header.size())) break;
    if (memcmp(preview_header.data(), "PREVIEW", 7U) != 0) break;

    const uint32_t section_length = read_u32_le_(preview_header.data() + 12U);
    const uint32_t source_width = read_u32_le_(preview_header.data() + 16U);
    const uint32_t source_height = read_u32_le_(preview_header.data() + 24U);
    if (source_width == 0U || source_height == 0U ||
        source_width > MAX_PREVIEW_DIMENSION || source_height > MAX_PREVIEW_DIMENSION) break;

    const uint64_t source_bytes = static_cast<uint64_t>(source_width) * source_height * 2ULL;
    if (section_length < PREVIEW_META_SIZE + source_bytes) break;
    const uint64_t image_end = static_cast<uint64_t>(preview_addr) + PREVIEW_HEADER_SIZE + source_bytes;
    if (this->active_file_size_ > 0U && image_end > this->active_file_size_) break;

    const uint16_t target_width = this->preview_target_width_ > 0U
                                      ? this->preview_target_width_
                                      : static_cast<uint16_t>(source_width);
    const uint16_t target_height = this->preview_target_height_ > 0U
                                       ? this->preview_target_height_
                                       : static_cast<uint16_t>(source_height);
    const size_t target_pixels = static_cast<size_t>(target_width) * target_height;
    new_pixels = static_cast<uint16_t *>(alloc_prefer_psram_(target_pixels * sizeof(uint16_t)));
    if (new_pixels == nullptr) break;

    std::vector<uint8_t> source_row(static_cast<size_t>(source_width) * 2U);
    uint32_t cached_source_y = UINT32_MAX;
    for (uint16_t y = 0; y < target_height; y++) {
      const uint32_t source_y = (static_cast<uint32_t>(y) * source_height) / target_height;
      if (source_y != cached_source_y) {
        const uint64_t row_offset = static_cast<uint64_t>(preview_addr) + PREVIEW_HEADER_SIZE +
                                    static_cast<uint64_t>(source_y) * source_width * 2ULL;
        if (row_offset > static_cast<uint64_t>(LONG_MAX) ||
            fseek(file, static_cast<long>(row_offset), SEEK_SET) != 0 ||
            !read_exact_(file, source_row.data(), source_row.size())) {
          cached_source_y = UINT32_MAX;
          break;
        }
        cached_source_y = source_y;
      }
      for (uint16_t x = 0; x < target_width; x++) {
        const uint32_t source_x = (static_cast<uint32_t>(x) * source_width) / target_width;
        const size_t pos = static_cast<size_t>(source_x) * 2U;
        new_pixels[static_cast<size_t>(y) * target_width + x] =
            static_cast<uint16_t>(source_row[pos]) |
            (static_cast<uint16_t>(source_row[pos + 1U]) << 8U);
      }
    }
    if (cached_source_y == UINT32_MAX) break;

    this->preview_rgb565_ = new_pixels;
    new_pixels = nullptr;
    this->preview_width_ = target_width;
    this->preview_height_ = target_height;
    this->preview_file_path_ = this->active_file_path_;
    this->preview_file_mtime_ = this->active_file_mtime_;
    this->preview_load_failed_ = false;
    this->preview_generation_++;
    ok = true;
    ESP_LOGI(TAG_V2, "PW0 preview ready: %s %lux%lu -> %ux%u RGB565",
             this->active_file_name_.c_str(), static_cast<unsigned long>(source_width),
             static_cast<unsigned long>(source_height), static_cast<unsigned>(target_width),
             static_cast<unsigned>(target_height));
  } while (false);

  if (new_pixels != nullptr) heap_caps_free(new_pixels);
  fclose(file);
  this->sd_card_->unlock();
  if (!ok) {
    this->preview_file_path_ = this->active_file_path_;
    this->preview_file_mtime_ = this->active_file_mtime_;
    this->preview_load_failed_ = true;
  }
  return ok;
}

uint16_t PhotonPW0Analyzer::get_preview_rgb565(uint16_t x, uint16_t y) const {
  if (this->preview_rgb565_ == nullptr || x >= this->preview_width_ || y >= this->preview_height_) return 0U;
  return this->preview_rgb565_[static_cast<size_t>(y) * this->preview_width_ + x];
}

float PhotonPW0Analyzer::resin_pixel_area_mm2_() const {
  if (this->resolution_x_ == 0U || this->resolution_y_ == 0U ||
      this->resin_build_width_mm_ <= 0.0f || this->resin_build_height_mm_ <= 0.0f) return 0.0f;
  return (this->resin_build_width_mm_ * this->resin_build_height_mm_) /
         (static_cast<float>(this->resolution_x_) * static_cast<float>(this->resolution_y_));
}

float PhotonPW0Analyzer::get_estimated_resin_ml() {
  return this->get_estimated_resin_ml(this->resin_correction_percent_);
}

float PhotonPW0Analyzer::get_estimated_resin_ml(float correction_percent) {
  const float area = this->resin_pixel_area_mm2_();
  if (area <= 0.0f) return 0.0f;
  const float correction = correction_percent > 0.0f ? correction_percent : 100.0f;
  return this->get_total_cured_pixel_mm() * area / 1000.0f * correction / 100.0f;
}

float PhotonPW0Analyzer::get_resin_consumed_ml(uint32_t one_based_layers) {
  return this->get_resin_consumed_ml(one_based_layers, this->resin_correction_percent_);
}

float PhotonPW0Analyzer::get_resin_consumed_ml(uint32_t one_based_layers, float correction_percent) {
  const float area = this->resin_pixel_area_mm2_();
  if (area <= 0.0f) return 0.0f;
  const float correction = correction_percent > 0.0f ? correction_percent : 100.0f;
  return this->get_cured_pixel_mm_for_layers(one_based_layers) * area / 1000.0f * correction / 100.0f;
}

float PhotonPW0Analyzer::get_resin_consumed_ml() {
  return this->get_resin_consumed_ml(this->layer_count_);
}

}  // namespace photon_pw0_analyzer
}  // namespace esphome
