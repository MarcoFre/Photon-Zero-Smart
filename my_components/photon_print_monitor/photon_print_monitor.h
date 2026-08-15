#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/photon_pw0_analyzer/photon_pw0_analyzer.h"
#include "esphome/components/photon_sd_card/photon_sd_card.h"
#include "esphome/components/photon_usb_msc/photon_usb_msc.h"
#include "esphome/core/component.h"

namespace esphome {
namespace photon_print_monitor {

enum class FatType : uint8_t {
  UNKNOWN = 0,
  FAT16,
  FAT32,
};

enum class PrintMonitorState : uint8_t {
  WAITING_PROFILE = 0,
  WAITING_MAP,
  ARMED,
  DETECTING,
  PRINTING,
  PAUSED,
  COMPLETE,
  ERROR,
};

struct FileExtent {
  uint64_t file_offset{0};
  uint32_t start_lba{0};
  uint32_t sector_count{0};
};

class PhotonPrintMonitor : public Component,
                           public photon_usb_msc::Read10Listener {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override {
    return setup_priority::DATA - 1.0f;
  }

  void set_sd_card(photon_sd_card::PhotonSDCard *sd_card) {
    this->sd_card_ = sd_card;
  }

  void set_usb_msc(photon_usb_msc::PhotonUSBMSC *usb_msc) {
    this->usb_msc_ = usb_msc;
  }

  void set_analyzer(
      photon_pw0_analyzer::PhotonPW0Analyzer *analyzer) {
    this->analyzer_ = analyzer;
  }

  void set_burst_gap(uint32_t value_ms) {
    this->burst_gap_ms_ = value_ms;
  }

  void set_max_burst_duration(uint32_t value_ms) {
    this->max_burst_duration_ms_ = value_ms;
  }

  void set_min_layer_bytes(uint32_t value) {
    this->min_layer_bytes_ = value;
  }

  void set_max_burst_reads(uint16_t value) {
    this->max_burst_reads_ = value;
  }

  void set_dominance_percent(uint8_t value) {
    this->dominance_percent_ = value;
  }

  void set_pause_factor(float value) {
    this->pause_factor_ = value;
  }

  void request_reset();

  PrintMonitorState get_state() const { return this->state_; }
  std::string get_status() const { return this->status_; }
  std::string get_map_status() const { return this->map_status_; }
  std::string get_last_error() const { return this->last_error_; }

  bool is_map_ready() const { return this->map_ready_; }
  bool is_tracking() const {
    return this->state_ == PrintMonitorState::PRINTING ||
           this->state_ == PrintMonitorState::PAUSED ||
           this->state_ == PrintMonitorState::COMPLETE;
  }
  bool is_printing() const {
    return this->state_ == PrintMonitorState::PRINTING;
  }
  bool is_paused() const {
    return this->state_ == PrintMonitorState::PAUSED;
  }
  bool is_complete() const {
    return this->state_ == PrintMonitorState::COMPLETE;
  }

  uint32_t get_current_layer() const { return this->current_layer_; }
  uint32_t get_total_layers() const;
  float get_progress_percent() const;
  uint32_t get_elapsed_seconds() const;
  uint32_t get_remaining_seconds() const;
  uint32_t get_estimated_total_seconds() const;
  uint32_t get_last_layer_age_ms() const;
  uint32_t get_detected_layer_bursts() const {
    return this->detected_layer_bursts_;
  }
  uint32_t get_file_extent_count() const {
    return static_cast<uint32_t>(this->file_extents_.size());
  }

  void on_read10_event(
      const photon_usb_msc::Read10Event &event) override;

 protected:
  static constexpr uint32_t SECTOR_SIZE = 512U;
  static constexpr uint8_t MAX_LAYER_HITS = 8U;
  static constexpr uint8_t CANDIDATE_HISTORY = 8U;

  struct LayerHit {
    uint32_t layer{0};
    uint32_t bytes{0};
  };

  struct BurstAccumulator {
    bool active{false};
    uint32_t started_ms{0};
    uint32_t last_ms{0};
    uint16_t read_count{0};
    uint32_t total_bytes{0};
    uint32_t mapped_bytes{0};
    std::array<LayerHit, MAX_LAYER_HITS> hits{};
    uint8_t hit_count{0};
    bool hit_overflow{false};
  };

  struct LayerCandidate {
    uint32_t timestamp_ms{0};
    uint32_t layer{0};
    uint32_t mapped_bytes{0};
  };

  void reset_tracking_(bool preserve_map);
  void set_state_(PrintMonitorState state, const std::string &status);
  void set_error_(const std::string &message);

  bool build_file_map_();
  bool detect_partition_and_bpb_();
  bool find_file_in_root_(uint32_t &first_cluster,
                          uint32_t &file_size);
  bool build_cluster_extents_(uint32_t first_cluster,
                              uint32_t file_size);

  bool read_sector_(uint32_t lba, uint8_t *buffer);
  bool read_fat_entry_(uint32_t cluster, uint32_t &next_cluster);
  bool map_disk_range_to_file_(uint64_t disk_start,
                               uint32_t length,
                               uint64_t &file_offset,
                               uint32_t &mapped_length) const;
  bool is_valid_data_cluster_(uint32_t cluster) const;
  bool is_end_of_chain_(uint32_t cluster) const;
  bool is_bad_cluster_(uint32_t cluster) const;

  static uint16_t read_u16_le_(const uint8_t *ptr);
  static uint32_t read_u32_le_(const uint8_t *ptr);
  static bool is_power_of_two_(uint32_t value);
  static std::string decode_short_name_(const uint8_t *entry);
  static std::string utf16_name_to_utf8_(
      const std::array<uint16_t, 260> &name);
  static bool equals_ignore_case_(const std::string &a,
                                  const std::string &b);

  void start_burst_(const photon_usb_msc::Read10Event &event);
  void add_event_to_burst_(const photon_usb_msc::Read10Event &event);
  void finalize_burst_();
  void add_layer_hit_(uint32_t layer, uint32_t bytes);
  void process_candidate_(const LayerCandidate &candidate);
  void add_detection_candidate_(const LayerCandidate &candidate);
  void try_lock_tracking_();
  bool interval_matches_layer_(uint32_t layer,
                               uint32_t interval_ms) const;
  void accept_tracked_layer_(const LayerCandidate &candidate);

  photon_sd_card::PhotonSDCard *sd_card_{nullptr};
  photon_usb_msc::PhotonUSBMSC *usb_msc_{nullptr};
  photon_pw0_analyzer::PhotonPW0Analyzer *analyzer_{nullptr};

  PrintMonitorState state_{PrintMonitorState::WAITING_PROFILE};
  std::string status_{"IN ATTESA PROFILO"};
  std::string map_status_{"Mappa file non disponibile"};
  std::string last_error_;

  bool reset_requested_{false};
  bool map_ready_{false};
  uint32_t mapped_profile_generation_{0};
  uint32_t last_map_attempt_ms_{0};

  FatType fat_type_{FatType::UNKNOWN};
  uint32_t partition_start_lba_{0};
  uint16_t bytes_per_sector_{SECTOR_SIZE};
  uint8_t sectors_per_cluster_{0};
  uint16_t reserved_sectors_{0};
  uint8_t fat_count_{0};
  uint32_t sectors_per_fat_{0};
  uint32_t fat_start_lba_{0};
  uint32_t root_dir_start_lba_{0};
  uint32_t root_dir_sectors_{0};
  uint32_t data_start_lba_{0};
  uint32_t root_cluster_{0};
  uint32_t total_clusters_{0};

  std::array<uint8_t, SECTOR_SIZE> sector_buffer_{};
  std::array<uint8_t, SECTOR_SIZE> fat_cache_{};
  uint32_t fat_cache_lba_{0xFFFFFFFFU};
  std::vector<FileExtent> file_extents_;

  BurstAccumulator burst_{};
  std::array<LayerCandidate, CANDIDATE_HISTORY> candidates_{};
  uint8_t candidate_count_{0};

  uint32_t current_layer_{0};
  uint32_t print_started_ms_{0};
  uint32_t last_layer_started_ms_{0};
  uint32_t completed_at_ms_{0};
  uint32_t detected_layer_bursts_{0};

  uint32_t burst_gap_ms_{1000};
  uint32_t max_burst_duration_ms_{2000};
  uint32_t min_layer_bytes_{512};
  uint16_t max_burst_reads_{96};
  uint8_t dominance_percent_{55};
  float pause_factor_{1.8f};
};

}  // namespace photon_print_monitor
}  // namespace esphome
