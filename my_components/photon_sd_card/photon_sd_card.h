#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"

#include "esphome/core/component.h"

namespace esphome {
namespace photon_sd_card {

struct PW0FileEntry {
  std::string name;
  uint32_t size{0};
  uint32_t mtime{0};
};

class PhotonSDCard : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  float get_setup_priority() const override {
    return setup_priority::BUS + 20.0f;
  }

  void set_mount_path(const std::string &mount_path) {
    this->mount_path_ = mount_path;
  }

  void set_mosi_pin(uint8_t pin) { this->mosi_pin_ = pin; }
  void set_miso_pin(uint8_t pin) { this->miso_pin_ = pin; }
  void set_clk_pin(uint8_t pin) { this->clk_pin_ = pin; }
  void set_cs_pin(uint8_t pin) { this->cs_pin_ = pin; }

  void set_frequency_khz(uint32_t frequency_khz) {
    this->frequency_khz_ = frequency_khz;
  }

  void set_max_files(uint8_t max_files) {
    this->max_files_ = max_files;
  }

  void set_retry_interval(uint32_t retry_interval_ms) {
    this->retry_interval_ms_ = retry_interval_ms;
  }

  void set_refresh_interval(uint32_t refresh_interval_ms) {
    this->refresh_interval_ms_ = refresh_interval_ms;
  }

  // Compatibility methods retained for the existing YAML.
  // FAT ownership is now controlled by photon_usb_msc.
  bool mount_card();
  void unmount_card();

  bool initialize_card();
  bool refresh();
  bool run_read_write_test();

  // Shared access guard used by local scans, network uploads and MSC
  // ownership changes. Only one operation may touch the FAT volume at a time.
  bool try_lock() {
    bool expected = false;
    return this->access_locked_.compare_exchange_strong(expected, true);
  }
  void unlock() { this->access_locked_.store(false); }
  bool is_busy() const { return this->access_locked_.load(); }

  void set_app_mounted(bool mounted);

  bool is_mounted() const { return this->app_mounted_; }
  bool is_card_initialized() const { return this->card_initialized_; }
  bool is_bus_initialized() const { return this->bus_initialized_; }

  sdmmc_card_t *get_card() {
    return this->card_initialized_ ? &this->card_storage_ : nullptr;
  }

  const std::string &get_mount_path() const { return this->mount_path_; }
  uint8_t get_max_files() const { return this->max_files_; }

  uint64_t get_total_bytes() const { return this->total_bytes_; }
  uint64_t get_free_bytes() const { return this->free_bytes_; }

  float get_total_mb() const {
    return static_cast<float>(this->total_bytes_) / 1048576.0f;
  }

  float get_free_mb() const {
    return static_cast<float>(this->free_bytes_) / 1048576.0f;
  }

  float get_used_mb() const {
    if (this->total_bytes_ < this->free_bytes_) {
      return 0.0f;
    }
    return static_cast<float>(this->total_bytes_ - this->free_bytes_) /
           1048576.0f;
  }

  uint32_t get_file_count() const { return this->file_count_; }
  uint32_t get_pw0_count() const { return this->pw0_count_; }

  // v2 indexed PW0 archive API. The catalog is refreshed lazily while the
  // card belongs to the application and is guarded by the shared SD lock.
  uint32_t get_pw0_generation();
  std::string get_pw0_name(uint32_t index);
  uint32_t get_pw0_size(uint32_t index);

  std::string get_card_name() const { return this->card_name_; }
  std::string get_file_list() const { return this->file_list_; }
  std::string get_last_error() const { return this->last_error_; }
  std::string get_test_result() const { return this->test_result_; }

 protected:
  bool initialize_bus_();
  void release_raw_resources_();
  bool refresh_unlocked_();
  bool update_space_info_();
  bool scan_root_();
  bool has_pw0_extension_(const std::string &name) const;
  void clear_app_data_(const std::string &message);
  void set_error_(const std::string &message);

  bool refresh_pw0_catalog_();

  std::string mount_path_{"/sdcard"};

  uint8_t mosi_pin_{1};
  uint8_t miso_pin_{3};
  uint8_t clk_pin_{2};
  uint8_t cs_pin_{41};

  uint32_t frequency_khz_{10000};
  uint32_t retry_interval_ms_{15000};
  uint32_t refresh_interval_ms_{30000};

  uint8_t max_files_{8};

  bool bus_initialized_{false};
  bool device_initialized_{false};
  bool card_initialized_{false};
  bool app_mounted_{false};
  std::atomic<bool> access_locked_{false};
  std::atomic<bool> refresh_requested_{false};

  sdspi_dev_handle_t sdspi_handle_{-1};
  sdmmc_host_t host_{};
  sdmmc_card_t card_storage_{};

  uint64_t total_bytes_{0};
  uint64_t free_bytes_{0};

  uint32_t file_count_{0};
  uint32_t pw0_count_{0};

  uint32_t last_init_attempt_ms_{0};
  uint32_t last_refresh_ms_{0};

  std::vector<PW0FileEntry> pw0_files_;
  uint32_t pw0_generation_{0};
  uint32_t last_pw0_catalog_scan_ms_{0};
  bool pw0_catalog_initialized_{false};

  std::string card_name_{"Non disponibile"};
  std::string file_list_{"MicroSD non inizializzata"};
  std::string last_error_;
  std::string test_result_{"Non eseguito"};
};

}  // namespace photon_sd_card
}  // namespace esphome
