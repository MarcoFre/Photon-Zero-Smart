#include "photon_zero_uart.h"

#include <cinttypes>

#include "esphome/core/log.h"

namespace esphome {
namespace photon_zero_uart {

static const char *const TAG = "photon_zero_uart";

void PhotonZeroUART::setup() {
  this->rx_buffer_.reserve(this->max_line_length_);
  ESP_LOGI(TAG, "Photon Zero UART component started");
}

void PhotonZeroUART::loop() {
  while (this->available() > 0) {
    uint8_t byte;
    if (!this->read_byte(&byte)) {
      break;
    }

    this->last_rx_ms_ = millis();
    this->has_received_data_ = true;
    this->process_byte_(byte);
  }
}

void PhotonZeroUART::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon Zero UART:");
  ESP_LOGCONFIG(TAG, "  UART bus configured through uart_id");
  ESP_LOGCONFIG(TAG, "  Response timeout: %" PRIu32 " ms",
                this->response_timeout_ms_);
  ESP_LOGCONFIG(TAG, "  Maximum line length: %u bytes",
                static_cast<unsigned int>(this->max_line_length_));
}

void PhotonZeroUART::send_command(const std::string &command) {
  std::string clean = command;

  while (!clean.empty() &&
         (clean.back() == '\r' || clean.back() == '\n')) {
    clean.pop_back();
  }

  if (clean.empty()) {
    ESP_LOGW(TAG, "Empty UART command ignored");
    return;
  }

  ESP_LOGD(TAG, "TX: %s", clean.c_str());

  this->write_str(clean.c_str());
  this->write_byte('\r');
  this->write_byte('\n');
}

bool PhotonZeroUART::is_connected() const {
  if (!this->has_received_data_) {
    return false;
  }

  return (millis() - this->last_rx_ms_) <= this->response_timeout_ms_;
}

uint32_t PhotonZeroUART::get_last_rx_age_ms() const {
  if (!this->has_received_data_) {
    return 0;
  }

  return millis() - this->last_rx_ms_;
}

void PhotonZeroUART::process_byte_(uint8_t byte) {
  if (byte == '\n') {
    this->process_line_();
    return;
  }

  if (byte == '\r') {
    return;
  }

  if (this->rx_buffer_.size() >= this->max_line_length_) {
    ESP_LOGW(TAG, "RX line exceeded %u bytes; buffer cleared",
             static_cast<unsigned int>(this->max_line_length_));
    this->rx_buffer_.clear();
    return;
  }

  this->rx_buffer_.push_back(static_cast<char>(byte));
}

void PhotonZeroUART::process_line_() {
  if (this->rx_buffer_.empty()) {
    return;
  }

  this->last_response_ = this->rx_buffer_;
  this->rx_line_count_++;

  ESP_LOGD(TAG, "RX: %s", this->last_response_.c_str());

  this->rx_buffer_.clear();
}

}  // namespace photon_zero_uart
}  // namespace esphome
