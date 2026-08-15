#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>

#include "tinyusb_msc.h"

#include "esphome/components/photon_sd_card/photon_sd_card.h"
#include "esphome/core/component.h"

namespace esphome {
namespace photon_usb_msc {

enum class RequestedMode : uint8_t {
  NONE = 0,
  APP = 1,
  USB = 2,
};

struct Read10Event {
  uint32_t timestamp_ms{0};
  uint32_t lba{0};
  uint32_t offset{0};
  uint32_t requested_bytes{0};
  uint32_t actual_bytes{0};
  uint32_t duration_us{0};
  int32_t result{0};
};

class PhotonUSBMSC : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override {
    return setup_priority::BUS + 10.0f;
  }

  void set_sd_card(photon_sd_card::PhotonSDCard *sd_card) {
    this->sd_card_ = sd_card;
  }

  void set_reconnect_delay(uint32_t delay_ms) {
    this->reconnect_delay_ms_ = delay_ms;
  }

  void set_read_monitor_enabled(bool enabled) {
    this->read_monitor_enabled_ = enabled;
  }

  void set_read_activity_timeout(uint32_t timeout_ms) {
    this->read_activity_timeout_ms_ = timeout_ms;
  }

  void set_read_session_timeout(uint32_t timeout_ms) {
    this->read_session_timeout_ms_ = timeout_ms;
  }

  void set_read_log_interval(uint32_t interval_ms) {
    this->read_log_interval_ms_ = interval_ms;
  }

  void set_log_individual_reads(bool enabled) {
    this->log_individual_reads_ = enabled;
  }

  void request_usb_mode();
  void request_app_mode();
  void request_read_monitor_reset();

  bool is_ready() const { return this->storage_ready_; }

  bool is_usb_mode() const {
    return this->current_mount_point_ ==
           TINYUSB_MSC_STORAGE_MOUNT_USB;
  }

  bool is_app_mode() const {
    return this->current_mount_point_ ==
           TINYUSB_MSC_STORAGE_MOUNT_APP;
  }

  bool is_host_connected() const;

  uint32_t get_switch_count() const {
    return this->switch_count_;
  }

  std::string get_status() const {
    return this->status_;
  }

  std::string get_last_error() const {
    return this->last_error_;
  }

  bool is_read_monitor_enabled() const {
    return this->read_monitor_enabled_;
  }

  bool is_read_active() const;

  bool is_read_session_active() const {
    return this->read_session_active_;
  }

  uint32_t get_last_read_lba() const {
    return this->last_read_lba_;
  }

  uint32_t get_last_read_offset() const {
    return this->last_read_offset_;
  }

  uint32_t get_last_read_bytes() const {
    return this->last_read_bytes_;
  }

  uint64_t get_last_read_absolute_byte() const {
    return this->last_read_absolute_byte_;
  }

  uint32_t get_last_read_duration_us() const {
    return this->last_read_duration_us_;
  }

  uint32_t get_max_read_duration_us() const {
    return this->max_read_duration_us_;
  }

  float get_average_read_duration_us() const {
    return this->average_read_duration_us_;
  }

  uint32_t get_read_count() const {
    return this->raw_read_count_.load(std::memory_order_relaxed);
  }

  uint32_t get_total_read_bytes() const {
    return this->raw_byte_count_.load(std::memory_order_relaxed);
  }

  float get_total_read_mb() const {
    return this->get_total_read_bytes() / 1048576.0f;
  }

  float get_reads_per_second() const {
    return this->reads_per_second_;
  }

  float get_kib_per_second() const {
    return this->bytes_per_second_ / 1024.0f;
  }

  uint32_t get_read_session_count() const {
    return this->read_session_count_;
  }

  uint32_t get_current_session_read_count() const {
    return this->current_session_read_count_;
  }

  float get_current_session_mb() const {
    return this->current_session_bytes_ / 1048576.0f;
  }

  uint32_t get_current_session_duration_ms() const;

  uint32_t get_last_session_duration_ms() const {
    return this->last_session_duration_ms_;
  }

  float get_sequential_percent() const;

  uint32_t get_jump_count() const {
    return this->jump_count_;
  }

  uint32_t get_overlap_count() const {
    return this->overlap_count_;
  }

  uint32_t get_dropped_read_events() const {
    return this->dropped_read_events_.load(
        std::memory_order_relaxed);
  }

  uint32_t get_last_read_age_ms() const;

  std::string get_read_monitor_status() const {
    return this->read_monitor_status_;
  }

  std::string get_last_read_summary() const {
    return this->last_read_summary_;
  }

  void record_read10(
      uint32_t lba,
      uint32_t offset,
      uint32_t requested_bytes,
      int32_t result,
      uint32_t duration_us);

  static PhotonUSBMSC *get_global_instance() {
    return global_instance_;
  }

 protected:
  static void storage_event_callback_(
      tinyusb_msc_storage_handle_t handle,
      tinyusb_msc_event_t *event,
      void *arg);

  void process_request_();
  void process_event_();
  bool switch_to_(tinyusb_msc_mount_point_t target);
  void schedule_reconnect_();
  void disconnect_usb_();
  void set_error_(const std::string &message);

  bool pop_read_event_(Read10Event &event);
  void process_read_event_(const Read10Event &event);
  void update_read_monitor_();
  void reset_read_monitor_();
  void finish_read_session_(uint32_t now_ms);

  photon_sd_card::PhotonSDCard *sd_card_{nullptr};

  tinyusb_msc_storage_handle_t storage_handle_{nullptr};

  bool driver_installed_{false};
  bool storage_ready_{false};

  tinyusb_msc_mount_point_t current_mount_point_{
      TINYUSB_MSC_STORAGE_MOUNT_APP};

  RequestedMode requested_mode_{RequestedMode::NONE};

  std::atomic<int> pending_event_id_{-1};
  std::atomic<int> pending_event_mount_point_{-1};

  bool reconnect_pending_{false};
  uint32_t reconnect_at_ms_{0};
  uint32_t reconnect_delay_ms_{2000};

  bool post_setup_detach_pending_{true};

  uint32_t switch_count_{0};

  std::string status_{"Inizializzazione USB MSC"};
  bool usb_logically_connected_{false};
  std::string last_error_;

  static constexpr uint16_t READ_RING_CAPACITY = 256;

  std::array<Read10Event, READ_RING_CAPACITY> read_ring_{};
  std::atomic<uint32_t> read_ring_write_{0};
  std::atomic<uint32_t> read_ring_read_{0};

  std::atomic<uint32_t> raw_read_count_{0};
  std::atomic<uint32_t> raw_byte_count_{0};
  std::atomic<uint32_t> dropped_read_events_{0};
  std::atomic<bool> read_monitor_reset_requested_{false};

  bool read_monitor_enabled_{true};
  bool log_individual_reads_{false};

  uint32_t read_activity_timeout_ms_{2000};
  uint32_t read_session_timeout_ms_{60000};
  uint32_t read_log_interval_ms_{5000};

  uint32_t last_read_timestamp_ms_{0};
  uint32_t last_read_lba_{0};
  uint32_t last_read_offset_{0};
  uint32_t last_read_bytes_{0};
  uint64_t last_read_absolute_byte_{0};

  uint32_t last_read_duration_us_{0};
  uint32_t max_read_duration_us_{0};
  float average_read_duration_us_{0.0f};
  uint64_t accumulated_read_duration_us_{0};
  uint32_t processed_read_count_{0};

  bool read_session_active_{false};
  uint32_t read_session_count_{0};
  uint32_t current_session_started_ms_{0};
  uint32_t current_session_last_read_ms_{0};
  uint32_t current_session_read_count_{0};
  uint32_t current_session_bytes_{0};

  uint32_t last_session_duration_ms_{0};
  uint32_t last_session_read_count_{0};
  uint32_t last_session_bytes_{0};

  bool previous_range_valid_{false};
  uint64_t previous_range_start_{0};
  uint64_t previous_range_end_{0};
  uint32_t transition_count_{0};
  uint32_t sequential_count_{0};
  uint32_t jump_count_{0};
  uint32_t overlap_count_{0};

  uint32_t rate_last_update_ms_{0};
  uint32_t rate_last_read_count_{0};
  uint32_t rate_last_byte_count_{0};
  float reads_per_second_{0.0f};
  float bytes_per_second_{0.0f};

  uint32_t read_last_log_ms_{0};

  std::string read_monitor_status_{"IN ATTESA"};
  std::string last_read_summary_{
      "Nessuna READ10 registrata"};

  static PhotonUSBMSC *global_instance_;
};

}  // namespace photon_usb_msc
}  // namespace esphome
