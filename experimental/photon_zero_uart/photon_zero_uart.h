#pragma once

#include <cstdint>
#include <string>

#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace photon_zero_uart {

class PhotonZeroUART : public uart::UARTDevice, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_response_timeout(uint32_t timeout_ms) {
    this->response_timeout_ms_ = timeout_ms;
  }

  void set_max_line_length(uint16_t max_line_length) {
    this->max_line_length_ = max_line_length;
  }

  void send_command(const std::string &command);

  std::string get_last_response() const {
    return this->last_response_;
  }

  bool is_connected() const;

  uint32_t get_rx_line_count() const {
    return this->rx_line_count_;
  }

  uint32_t get_last_rx_age_ms() const;

 protected:
  void process_byte_(uint8_t byte);
  void process_line_();

  std::string rx_buffer_;
  std::string last_response_;

  uint32_t last_rx_ms_{0};
  uint32_t rx_line_count_{0};
  uint32_t response_timeout_ms_{5000};

  uint16_t max_line_length_{512};
  bool has_received_data_{false};
};

}  // namespace photon_zero_uart
}  // namespace esphome
