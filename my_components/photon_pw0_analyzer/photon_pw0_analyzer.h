#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "esphome/components/photon_sd_card/photon_sd_card.h"
#include "esphome/core/component.h"

namespace esphome {
namespace photon_pw0_analyzer {

enum ProjectionMode : uint8_t { AUTO = 0, X = 1, Y = 2 };

enum class AnalyzerState : uint8_t {
  IDLE = 0, WAITING_FOR_SD, OPENING, READING_LAYERS, FINALIZING, READY, ERROR,
};

struct PW0LayerRecord {
  uint32_t data_offset{0};
  uint32_t data_size{0};
  float lift_distance_mm{0.0f};
  float lift_speed_mm_s{0.0f};
  float exposure_s{0.0f};
  float layer_height_mm{0.0f};
  uint32_t white_pixels{0};
  uint32_t reserved{0};
};

class PhotonPW0Analyzer : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_sd_card(photon_sd_card::PhotonSDCard *sd_card) { this->sd_card_ = sd_card; }
  void set_file_name(const std::string &file_name) { this->configured_file_name_ = file_name; }
  void set_auto_analyze(bool value) { this->auto_analyze_ = value; }
  void set_rescan_interval(uint32_t value_ms) { this->rescan_interval_ms_ = value_ms; }
  void set_profile_width(uint16_t value) { this->profile_width_ = value; }
  void set_profile_height(uint16_t value) { this->profile_height_ = value; }
  void set_projection_mode(ProjectionMode value) { this->projection_mode_ = value; }
  void set_machine_overhead_ms(uint32_t value_ms) { this->machine_overhead_s_ = static_cast<float>(value_ms) / 1000.0f; }
  void set_loop_budget_ms(uint32_t value_ms) { this->loop_budget_ms_ = value_ms; }
  void set_preview_width(uint16_t value) { this->preview_target_width_ = value; }
  void set_preview_height(uint16_t value) { this->preview_target_height_ = value; }
  void set_resin_build_width_mm(float value) { this->resin_build_width_mm_ = value; }
  void set_resin_build_height_mm(float value) { this->resin_build_height_mm_ = value; }
  void set_resin_correction_percent(float value) { this->resin_correction_percent_ = value; }

  void request_analyze();
  void request_analyze_file(const std::string &file_name);
  void clear_result();

  bool is_analyzing() const {
    return this->state_ == AnalyzerState::OPENING || this->state_ == AnalyzerState::READING_LAYERS ||
           this->state_ == AnalyzerState::FINALIZING;
  }
  bool is_ready() const { return this->state_ == AnalyzerState::READY; }
  bool has_error() const { return this->state_ == AnalyzerState::ERROR; }

  float get_progress_percent() const;
  std::string get_status() const { return this->status_; }
  std::string get_last_error() const { return this->last_error_; }
  std::string get_file_name() const { return this->active_file_name_; }
  std::string get_file_path() const { return this->active_file_path_; }
  std::string get_projection_name() const { return this->selected_projection_name_; }

  uint32_t get_file_size_bytes() const { return this->active_file_size_; }
  uint32_t get_layer_count() const { return this->layer_count_; }
  uint32_t get_layers_processed() const { return this->current_layer_index_; }
  uint32_t get_bottom_layer_count() const { return this->bottom_layer_count_; }
  uint32_t get_resolution_x() const { return this->resolution_x_; }
  uint32_t get_resolution_y() const { return this->resolution_y_; }
  float get_layer_height_mm() const { return this->layer_height_mm_; }
  float get_total_height_mm() const { return this->total_height_mm_; }
  float get_normal_exposure_s() const { return this->normal_exposure_s_; }
  float get_bottom_exposure_s() const { return this->bottom_exposure_s_; }
  float get_off_time_s() const { return this->off_time_s_; }
  float get_lift_distance_mm() const { return this->lift_distance_mm_; }
  float get_lift_speed_mm_s() const { return this->lift_speed_mm_s_; }
  float get_retract_speed_mm_s() const { return this->retract_speed_mm_s_; }
  float get_estimated_print_seconds() const { return this->estimated_print_seconds_; }
  float get_machine_overhead_s() const { return this->machine_overhead_s_; }

  float get_layer_cycle_seconds(uint32_t zero_based_layer) const;
  float get_nominal_seconds_before_layer(uint32_t one_based_layer) const;
  float get_nominal_remaining_seconds_from_layer(uint32_t one_based_layer) const;
  int32_t find_layer_overlapping_range(uint32_t file_offset, uint32_t length,
                                       uint32_t *overlap_bytes = nullptr) const;
  uint32_t get_layer_data_offset(uint32_t zero_based_layer) const;
  uint32_t get_layer_data_size(uint32_t zero_based_layer) const;

  uint16_t get_profile_width() const { return this->profile_width_; }
  uint16_t get_profile_height() const { return this->profile_height_; }
  uint32_t get_profile_generation() const { return this->profile_generation_; }
  bool get_profile_pixel(uint16_t x, uint16_t y) const;
  uint16_t get_profile_row_first(uint16_t y) const;
  uint16_t get_profile_row_last(uint16_t y) const;

  bool is_preview_ready();
  uint32_t get_preview_generation() const { return this->preview_generation_; }
  uint16_t get_preview_width() const { return this->preview_width_; }
  uint16_t get_preview_height() const { return this->preview_height_; }
  uint16_t get_preview_rgb565(uint16_t x, uint16_t y) const;

  float get_total_cured_pixel_mm();
  float get_cured_pixel_mm_for_layers(uint32_t one_based_layers);
  float get_estimated_resin_ml();
  float get_estimated_resin_ml(float correction_percent);
  float get_resin_consumed_ml(uint32_t one_based_layers);
  float get_resin_consumed_ml(uint32_t one_based_layers, float correction_percent);
  float get_resin_consumed_ml();

 protected:
  bool begin_analysis_();
  bool find_candidate_file_(std::string &path, std::string &name, uint32_t &size, uint32_t &mtime) const;
  bool open_and_parse_();
  bool parse_header_and_layers_(FILE *file);
  bool process_one_layer_();
  bool decode_layer_projection_(const PW0LayerRecord &record, uint16_t profile_row);
  void finalize_profile_();
  void choose_projection_();
  void normalize_profile_(const std::vector<uint8_t> &source);
  float calculate_projection_score_(const std::vector<uint8_t> &source) const;
  void finish_analysis_();
  void fail_(const std::string &message);
  void close_file_and_unlock_();
  void reset_work_buffers_();
  bool check_for_changed_file_();

  static bool has_pw0_extension_(const std::string &name);
  static uint32_t read_u32_le_(const uint8_t *ptr);
  static float read_f32_le_(const uint8_t *ptr);
  static bool find_tag_in_file_(FILE *file, const char *tag, uint32_t scan_limit, uint32_t &offset);

  size_t bitmap_row_bytes_() const { return (this->profile_width_ + 7U) / 8U; }
  bool bitmap_get_(const std::vector<uint8_t> &bitmap, uint16_t x, uint16_t y) const;
  void bitmap_set_(std::vector<uint8_t> &bitmap, uint16_t x, uint16_t y);
  void bitmap_clear_(std::vector<uint8_t> &bitmap);
  bool load_preview_();
  void clear_preview_cache_();
  float resin_pixel_area_mm2_() const;

  photon_sd_card::PhotonSDCard *sd_card_{nullptr};
  std::string configured_file_name_;
  std::string requested_file_name_;
  bool auto_analyze_{true};
  bool analyze_requested_{false};
  bool force_reanalyze_{false};
  uint32_t rescan_interval_ms_{30000};
  uint32_t loop_budget_ms_{12};
  uint32_t last_rescan_ms_{0};
  ProjectionMode projection_mode_{ProjectionMode::AUTO};
  uint16_t profile_width_{118};
  uint16_t profile_height_{110};
  float machine_overhead_s_{0.660f};
  AnalyzerState state_{AnalyzerState::IDLE};
  std::string status_{"IN ATTESA"};
  std::string last_error_;
  std::string active_file_name_;
  std::string active_file_path_;
  uint32_t active_file_size_{0};
  uint32_t active_file_mtime_{0};
  uint32_t resolution_x_{0};
  uint32_t resolution_y_{0};
  uint32_t layer_count_{0};
  uint32_t bottom_layer_count_{0};
  float layer_height_mm_{0.0f};
  float total_height_mm_{0.0f};
  float normal_exposure_s_{0.0f};
  float bottom_exposure_s_{0.0f};
  float off_time_s_{0.0f};
  float lift_distance_mm_{0.0f};
  float lift_speed_mm_s_{0.0f};
  float retract_speed_mm_s_{0.0f};
  float estimated_print_seconds_{0.0f};
  FILE *file_{nullptr};
  bool sd_locked_{false};
  uint32_t current_layer_index_{0};
  std::vector<PW0LayerRecord> layer_records_;
  std::vector<float> cumulative_layer_seconds_;
  std::vector<uint8_t> compressed_layer_;
  std::vector<uint8_t> projection_x_occupancy_;
  std::vector<uint8_t> projection_y_occupancy_;
  std::vector<uint8_t> raw_profile_x_;
  std::vector<uint8_t> raw_profile_y_;
  std::vector<uint8_t> profile_bitmap_;
  std::string selected_projection_name_{"--"};
  uint32_t profile_generation_{0};

  uint16_t preview_target_width_{224};
  uint16_t preview_target_height_{168};
  uint16_t preview_width_{0};
  uint16_t preview_height_{0};
  uint16_t *preview_rgb565_{nullptr};
  std::string preview_file_path_;
  uint32_t preview_file_mtime_{0};
  uint32_t preview_generation_{0};
  bool preview_load_failed_{false};
  float resin_build_width_mm_{55.44f};
  float resin_build_height_mm_{98.64f};
  float resin_correction_percent_{110.0f};
};

}  // namespace photon_pw0_analyzer
}  // namespace esphome
