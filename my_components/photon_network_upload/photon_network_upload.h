#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esphome/components/photon_sd_card/photon_sd_card.h"
#include "esphome/components/photon_usb_msc/photon_usb_msc.h"
#include "esphome/core/component.h"

namespace esphome {
namespace photon_network_upload {

class PhotonNetworkUpload : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;

  float get_setup_priority() const override {
    return setup_priority::AFTER_WIFI;
  }

  void set_sd_card(photon_sd_card::PhotonSDCard *sd_card) {
    this->sd_card_ = sd_card;
  }

  void set_usb_msc(photon_usb_msc::PhotonUSBMSC *usb_msc) {
    this->usb_msc_ = usb_msc;
  }

  void set_port(uint16_t port) { this->port_ = port; }
  void set_max_upload_size(uint32_t bytes) {
    this->max_upload_size_ = bytes;
  }
  void set_buffer_size(uint32_t bytes) {
    this->buffer_size_ = bytes;
  }
  void set_upload_token(const std::string &token) {
    this->upload_token_ = token;
  }
  void set_overwrite_existing(bool overwrite) {
    this->overwrite_existing_ = overwrite;
  }

  bool is_server_running() const { return this->server_ != nullptr; }
  bool is_upload_active() const { return this->upload_active_.load(); }

  float get_progress_percent() const;
  float get_received_mb() const;
  float get_expected_mb() const;

  uint32_t get_success_count() const {
    return this->success_count_.load();
  }
  uint32_t get_error_count() const {
    return this->error_count_.load();
  }
  uint32_t get_last_duration_ms() const {
    return this->last_duration_ms_.load();
  }

  std::string get_status() const;
  std::string get_last_filename() const;
  std::string get_last_error() const;

 protected:
  static esp_err_t root_handler_(httpd_req_t *request);
  static esp_err_t status_handler_(httpd_req_t *request);
  static esp_err_t upload_handler_(httpd_req_t *request);

  esp_err_t handle_root_(httpd_req_t *request);
  esp_err_t handle_status_(httpd_req_t *request);
  esp_err_t handle_upload_(httpd_req_t *request);

  bool start_server_();
  void stop_server_();

  bool authorize_(httpd_req_t *request) const;
  bool extract_filename_(httpd_req_t *request,
                         std::string &filename,
                         std::string &error) const;
  bool validate_filename_(const std::string &filename,
                          std::string &error) const;
  bool has_pw0_extension_(const std::string &filename) const;
  bool has_enough_space_(uint32_t required_bytes,
                         std::string &error) const;

  bool install_uploaded_file_(const std::string &temporary_path,
                              const std::string &final_path,
                              std::string &error) const;

  static std::string percent_decode_(const char *value);
  static std::string json_escape_(const std::string &value);

  void set_status_(const std::string &status);
  void set_last_filename_(const std::string &filename);
  void set_last_error_(const std::string &error);
  void clear_last_error_();
  void finish_with_error_(const std::string &error,
                          const std::string &temporary_path = "");

  photon_sd_card::PhotonSDCard *sd_card_{nullptr};
  photon_usb_msc::PhotonUSBMSC *usb_msc_{nullptr};

  httpd_handle_t server_{nullptr};
  uint16_t port_{8080};
  uint32_t max_upload_size_{450U * 1024U * 1024U};
  uint32_t buffer_size_{8192};
  bool overwrite_existing_{true};
  std::string upload_token_;

  std::atomic<bool> upload_active_{false};
  std::atomic<bool> refresh_pending_{false};
  std::atomic<uint32_t> received_bytes_{0};
  std::atomic<uint32_t> expected_bytes_{0};
  std::atomic<uint32_t> success_count_{0};
  std::atomic<uint32_t> error_count_{0};
  std::atomic<uint32_t> last_duration_ms_{0};

  mutable SemaphoreHandle_t state_mutex_{nullptr};
  std::string status_{"SERVER NON AVVIATO"};
  std::string last_filename_{"Nessun file caricato"};
  std::string last_error_;
};

}  // namespace photon_network_upload
}  // namespace esphome
