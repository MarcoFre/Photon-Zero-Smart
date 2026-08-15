#include "photon_usb_msc.h"

#include <algorithm>
#include <inttypes.h>
#include <cstdio>

#include "esp_timer.h"

#include "esp_err.h"
#include "tusb.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_usb_msc {

static const char *const TAG = "photon_usb_msc";
static const char *const COMPONENT_VERSION = "0.1.3-read-monitor";
static constexpr uint32_t MSC_LOGICAL_BLOCK_SIZE = 512;

PhotonUSBMSC *PhotonUSBMSC::global_instance_ = nullptr;

void PhotonUSBMSC::setup() {
  ESP_LOGI(TAG, "Starting Photon USB MSC component v%s",
           COMPONENT_VERSION);

  global_instance_ = this;

  if (this->sd_card_ == nullptr) {
    this->set_error_("Componente microSD non configurato");
    this->mark_failed();
    return;
  }

  sdmmc_card_t *card = this->sd_card_->get_card();

  if (card == nullptr) {
    this->set_error_("MicroSD grezza non inizializzata");
    this->mark_failed();
    return;
  }

  tinyusb_msc_driver_config_t driver_config{};
  driver_config.user_flags.val = 0;
  driver_config.user_flags.auto_mount_off = 1;
  driver_config.callback =
      &PhotonUSBMSC::storage_event_callback_;
  driver_config.callback_arg = this;

  esp_err_t result =
      tinyusb_msc_install_driver(&driver_config);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("tinyusb_msc_install_driver: ") +
        esp_err_to_name(result));
    this->mark_failed();
    return;
  }

  this->driver_installed_ = true;

  tinyusb_msc_storage_config_t storage_config{};
  storage_config.medium.card = card;

  storage_config.fat_fs.base_path =
      const_cast<char *>(
          this->sd_card_->get_mount_path().c_str());
  storage_config.fat_fs.config.format_if_mount_failed = false;
  storage_config.fat_fs.config.max_files =
      this->sd_card_->get_max_files();
  storage_config.fat_fs.config.allocation_unit_size =
      16 * 1024;
  storage_config.fat_fs.do_not_format = true;
  storage_config.fat_fs.format_flags = 0;

  // Safe default: ESPHome owns the filesystem after boot.
  storage_config.mount_point =
      TINYUSB_MSC_STORAGE_MOUNT_APP;

  result = tinyusb_msc_new_storage_sdmmc(
      &storage_config,
      &this->storage_handle_);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("tinyusb_msc_new_storage_sdmmc: ") +
        esp_err_to_name(result));
    this->mark_failed();
    return;
  }

  this->storage_ready_ = true;
  this->current_mount_point_ =
      TINYUSB_MSC_STORAGE_MOUNT_APP;
  this->status_ = "MICROSD LOCALE";
  this->last_error_.clear();

  this->sd_card_->set_app_mounted(true);

  // Critical for slow/simple hosts such as the Photon Zero:
  // do not let the host enumerate an MSC device before the medium is
  // intentionally exposed. Power remains available through VBUS, while
  // D+/D- are logically detached.
  this->disconnect_usb_();
  this->reset_read_monitor_();

  ESP_LOGI(TAG,
           "USB MSC storage created; initial owner is ESPHome");
  ESP_LOGI(TAG,
           "USB data interface kept detached until exposure is requested");
}

void PhotonUSBMSC::loop() {
  // PhotonUSBMSC is initialized at BUS + 10, while ESPHome's TinyUSB driver
  // is initialized later at BUS. Calling tud_disconnect() in setup() alone
  // cannot keep the native USB peripheral detached because the subsequent
  // TinyUSB installation connects it again. loop() starts only after every
  // component has completed setup, so repeat the detach exactly once here.
  if (this->post_setup_detach_pending_) {
    this->post_setup_detach_pending_ = false;

    if (this->is_app_mode()) {
      this->disconnect_usb_();
      ESP_LOGI(TAG,
               "USB data detached after TinyUSB driver initialization");
    }
  }

  this->process_event_();
  this->process_request_();
  this->update_read_monitor_();

  if (this->reconnect_pending_ &&
      static_cast<int32_t>(
          millis() - this->reconnect_at_ms_) >= 0) {
    this->reconnect_pending_ = false;

    // Reconnect only when the microSD belongs to the USB host.
    if (this->is_usb_mode()) {
      tud_connect();
      this->usb_logically_connected_ = true;
      this->status_ = "MICROSD ESPOSTA VIA USB";
      ESP_LOGI(TAG,
               "USB device connected with storage already ready");
    }
  }
}

void PhotonUSBMSC::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon USB MSC:");
  ESP_LOGCONFIG(TAG, "  Component version: %s",
                COMPONENT_VERSION);
  ESP_LOGCONFIG(TAG, "  Driver installed: %s",
                YESNO(this->driver_installed_));
  ESP_LOGCONFIG(TAG, "  Storage ready: %s",
                YESNO(this->storage_ready_));
  ESP_LOGCONFIG(TAG, "  Initial safe mode: application");
  ESP_LOGCONFIG(TAG, "  USB detached while in application mode: YES");
  ESP_LOGCONFIG(TAG, "  Post-setup USB detach fix: ENABLED");
  ESP_LOGCONFIG(TAG, "  Reconnect delay: %" PRIu32 " ms",
                this->reconnect_delay_ms_);
  ESP_LOGCONFIG(TAG, "  READ10 monitor: %s",
                YESNO(this->read_monitor_enabled_));
  ESP_LOGCONFIG(TAG, "  READ10 activity timeout: %" PRIu32 " ms",
                this->read_activity_timeout_ms_);
  ESP_LOGCONFIG(TAG, "  READ10 session timeout: %" PRIu32 " ms",
                this->read_session_timeout_ms_);
  ESP_LOGCONFIG(TAG, "  READ10 summary interval: %" PRIu32 " ms",
                this->read_log_interval_ms_);
  ESP_LOGCONFIG(TAG, "  Individual READ10 logs: %s",
                YESNO(this->log_individual_reads_));

#ifdef CONFIG_TINYUSB_MSC_ENABLED
  ESP_LOGCONFIG(TAG, "  TinyUSB MSC class: ENABLED");
#else
  ESP_LOGCONFIG(TAG, "  TinyUSB MSC class: DISABLED");
#endif

#ifdef CONFIG_TINYUSB_MSC_BUFSIZE
  ESP_LOGCONFIG(TAG, "  TinyUSB MSC buffer: %d bytes",
                CONFIG_TINYUSB_MSC_BUFSIZE);
#endif

  ESP_LOGCONFIG(
      TAG,
      "  Current owner: %s",
      this->is_usb_mode() ? "USB HOST" : "ESPHOME");

  if (!this->last_error_.empty()) {
    ESP_LOGCONFIG(TAG, "  Last error: %s",
                  this->last_error_.c_str());
  }
}

void PhotonUSBMSC::request_usb_mode() {
  if (!this->storage_ready_) {
    this->set_error_("Richiesta USB con storage non pronto");
    return;
  }

  this->requested_mode_ = RequestedMode::USB;
  this->status_ = "PASSAGGIO ALLA PORTA USB...";
}

void PhotonUSBMSC::request_app_mode() {
  if (!this->storage_ready_) {
    this->set_error_("Richiesta ESPHome con storage non pronto");
    return;
  }

  this->requested_mode_ = RequestedMode::APP;
  this->status_ = "RIPRISTINO MICROSD LOCALE...";
}

void PhotonUSBMSC::request_read_monitor_reset() {
  this->read_monitor_reset_requested_.store(
      true, std::memory_order_release);
  App.wake_loop_threadsafe();
}

bool PhotonUSBMSC::is_read_active() const {
  if (!this->read_monitor_enabled_ ||
      this->last_read_timestamp_ms_ == 0) {
    return false;
  }

  return static_cast<uint32_t>(
             millis() - this->last_read_timestamp_ms_) <=
         this->read_activity_timeout_ms_;
}

uint32_t PhotonUSBMSC::get_last_read_age_ms() const {
  if (this->last_read_timestamp_ms_ == 0) {
    return 0;
  }

  return static_cast<uint32_t>(
      millis() - this->last_read_timestamp_ms_);
}

uint32_t PhotonUSBMSC::get_current_session_duration_ms() const {
  if (!this->read_session_active_ ||
      this->current_session_started_ms_ == 0) {
    return 0;
  }

  return static_cast<uint32_t>(
      millis() - this->current_session_started_ms_);
}

float PhotonUSBMSC::get_sequential_percent() const {
  if (this->transition_count_ == 0) {
    return 0.0f;
  }

  return 100.0f *
         static_cast<float>(this->sequential_count_) /
         static_cast<float>(this->transition_count_);
}

bool PhotonUSBMSC::is_host_connected() const {
  return this->is_usb_mode() &&
         this->usb_logically_connected_ &&
         tud_connected();
}

void PhotonUSBMSC::process_request_() {
  const RequestedMode request = this->requested_mode_;

  if (request == RequestedMode::NONE) {
    return;
  }

  this->requested_mode_ = RequestedMode::NONE;

  if (request == RequestedMode::USB) {
    this->switch_to_(TINYUSB_MSC_STORAGE_MOUNT_USB);
  } else {
    this->switch_to_(TINYUSB_MSC_STORAGE_MOUNT_APP);
  }
}

bool PhotonUSBMSC::switch_to_(
    tinyusb_msc_mount_point_t target) {
  if (!this->storage_ready_ ||
      this->storage_handle_ == nullptr) {
    this->set_error_("Storage MSC non pronto");
    return false;
  }

  // Serialize ownership changes with network uploads, scans and local tests.
  // This closes the race where the FAT volume could be unmounted while a
  // file was still being written by the HTTP server task.
  if (!this->sd_card_->try_lock()) {
    this->last_error_ = "MicroSD occupata: attendere la fine del caricamento";
    this->status_ = "MICROSD OCCUPATA";
    ESP_LOGW(TAG, "%s", this->last_error_.c_str());
    return false;
  }

  bool sd_locked = true;
  auto unlock_sd = [&]() {
    if (sd_locked) {
      this->sd_card_->unlock();
      sd_locked = false;
    }
  };

  // Always detach first. If the same USB mode is requested again, this
  // becomes an explicit rescan request for a host that cached the device.
  this->disconnect_usb_();

  if (target == this->current_mount_point_) {
    if (target == TINYUSB_MSC_STORAGE_MOUNT_USB) {
      this->status_ = "ATTESA RICONNESSIONE USB...";
      this->schedule_reconnect_();
      ESP_LOGI(TAG,
               "USB exposure requested again; forcing clean re-enumeration");
    } else {
      this->status_ = "MICROSD LOCALE";
      ESP_LOGI(TAG,
               "microSD already local; USB remains detached");
    }

    this->last_error_.clear();
    unlock_sd();
    return true;
  }

  const esp_err_t result =
      tinyusb_msc_set_storage_mount_point(
          this->storage_handle_,
          target);

  if (result != ESP_OK) {
    unlock_sd();
    this->set_error_(
        std::string("Cambio proprietario MSC: ") +
        esp_err_to_name(result));
    return false;
  }

  tinyusb_msc_mount_point_t confirmed =
      this->current_mount_point_;

  const esp_err_t get_result =
      tinyusb_msc_get_storage_mount_point(
          this->storage_handle_,
          &confirmed);

  if (get_result != ESP_OK) {
    unlock_sd();
    this->set_error_(
        std::string("Lettura stato MSC: ") +
        esp_err_to_name(get_result));
    return false;
  }

  this->current_mount_point_ = confirmed;
  this->switch_count_++;

  if (confirmed == TINYUSB_MSC_STORAGE_MOUNT_USB) {
    this->sd_card_->set_app_mounted(false);
    this->status_ = "ATTESA RICONNESSIONE USB...";
    this->schedule_reconnect_();

    ESP_LOGI(TAG,
             "microSD transferred to USB host; "
             "enumeration scheduled after %" PRIu32 " ms",
             this->reconnect_delay_ms_);
  } else {
    // In application mode the USB data interface deliberately stays
    // detached. This avoids presenting an empty/not-ready MSC medium.
    this->sd_card_->set_app_mounted(true);
    this->status_ = "MICROSD LOCALE";

    ESP_LOGI(TAG,
             "microSD returned to ESPHome; USB data remains detached");
  }

  this->last_error_.clear();
  unlock_sd();
  return true;
}

void PhotonUSBMSC::schedule_reconnect_() {
  this->reconnect_at_ms_ =
      millis() + this->reconnect_delay_ms_;
  this->reconnect_pending_ = true;
}

void PhotonUSBMSC::disconnect_usb_() {
  this->reconnect_pending_ = false;
  tud_disconnect();
  this->usb_logically_connected_ = false;
}

void PhotonUSBMSC::storage_event_callback_(
    tinyusb_msc_storage_handle_t handle,
    tinyusb_msc_event_t *event,
    void *arg) {
  (void) handle;

  auto *self = static_cast<PhotonUSBMSC *>(arg);

  if (self == nullptr || event == nullptr) {
    return;
  }

  self->pending_event_mount_point_.store(
      static_cast<int>(event->mount_point));
  self->pending_event_id_.store(
      static_cast<int>(event->id));

  App.wake_loop_threadsafe();
}

void PhotonUSBMSC::process_event_() {
  const int event_id =
      this->pending_event_id_.exchange(-1);

  if (event_id < 0) {
    return;
  }

  const int mount_point =
      this->pending_event_mount_point_.exchange(-1);

  const char *owner =
      mount_point ==
              static_cast<int>(
                  TINYUSB_MSC_STORAGE_MOUNT_USB)
          ? "USB"
          : "APP";

  switch (
      static_cast<tinyusb_msc_event_id_t>(event_id)) {
    case TINYUSB_MSC_EVENT_MOUNT_START:
      ESP_LOGD(TAG, "MSC ownership change started: %s",
               owner);
      break;

    case TINYUSB_MSC_EVENT_MOUNT_COMPLETE:
      ESP_LOGI(TAG, "MSC ownership change complete: %s",
               owner);
      break;

    case TINYUSB_MSC_EVENT_FORMAT_REQUIRED:
      this->set_error_(
          "Filesystem non riconosciuto: formattazione richiesta");
      break;

    case TINYUSB_MSC_EVENT_MOUNT_FAILED:
      this->set_error_("Cambio proprietario MSC fallito");
      break;

    case TINYUSB_MSC_EVENT_FORMAT_FAILED:
      this->set_error_("Formattazione MSC fallita");
      break;

    default:
      ESP_LOGW(TAG, "Evento MSC sconosciuto: %d",
               event_id);
      break;
  }
}

void PhotonUSBMSC::set_error_(
    const std::string &message) {
  this->last_error_ = message;
  this->status_ = "ERRORE USB MSC";
  ESP_LOGE(TAG, "%s", message.c_str());
}


void PhotonUSBMSC::record_read10(
    uint32_t lba,
    uint32_t offset,
    uint32_t requested_bytes,
    int32_t result,
    uint32_t duration_us) {
  if (!this->read_monitor_enabled_) {
    return;
  }

  const uint32_t actual_bytes =
      result > 0 ? static_cast<uint32_t>(result) : 0U;

  this->raw_read_count_.fetch_add(
      1, std::memory_order_relaxed);
  this->raw_byte_count_.fetch_add(
      actual_bytes, std::memory_order_relaxed);

  const uint32_t write =
      this->read_ring_write_.load(
          std::memory_order_relaxed);
  const uint32_t next =
      static_cast<uint32_t>(
          (write + 1U) % READ_RING_CAPACITY);
  const uint32_t read =
      this->read_ring_read_.load(
          std::memory_order_acquire);

  if (next == read) {
    this->dropped_read_events_.fetch_add(
        1, std::memory_order_relaxed);
    return;
  }

  const bool was_empty = write == read;

  this->read_ring_[write] = Read10Event{
      millis(),
      lba,
      offset,
      requested_bytes,
      actual_bytes,
      duration_us,
      result};

  this->read_ring_write_.store(
      next, std::memory_order_release);

  if (was_empty) {
    App.wake_loop_threadsafe();
  }
}

bool PhotonUSBMSC::pop_read_event_(
    Read10Event &event) {
  const uint32_t read =
      this->read_ring_read_.load(
          std::memory_order_relaxed);
  const uint32_t write =
      this->read_ring_write_.load(
          std::memory_order_acquire);

  if (read == write) {
    return false;
  }

  event = this->read_ring_[read];

  this->read_ring_read_.store(
      static_cast<uint32_t>(
          (read + 1U) % READ_RING_CAPACITY),
      std::memory_order_release);

  return true;
}

void PhotonUSBMSC::process_read_event_(
    const Read10Event &event) {
  const uint64_t absolute_start =
      static_cast<uint64_t>(event.lba) *
          MSC_LOGICAL_BLOCK_SIZE +
      event.offset;
  const uint64_t absolute_end =
      absolute_start + event.actual_bytes;

  if (!this->read_session_active_ ||
      static_cast<uint32_t>(
          event.timestamp_ms -
          this->current_session_last_read_ms_) >
          this->read_session_timeout_ms_) {
    if (this->read_session_active_) {
      this->finish_read_session_(
          event.timestamp_ms);
    }

    this->read_session_active_ = true;
    this->read_session_count_++;
    this->current_session_started_ms_ =
        event.timestamp_ms;
    this->current_session_last_read_ms_ =
        event.timestamp_ms;
    this->current_session_read_count_ = 0;
    this->current_session_bytes_ = 0;
    this->previous_range_valid_ = false;

    ESP_LOGI(
        TAG,
        "READ10 session #%" PRIu32 " started",
        this->read_session_count_);
  }

  this->current_session_last_read_ms_ =
      event.timestamp_ms;
  this->current_session_read_count_++;
  this->current_session_bytes_ +=
      event.actual_bytes;

  this->last_read_timestamp_ms_ =
      event.timestamp_ms;
  this->last_read_lba_ = event.lba;
  this->last_read_offset_ = event.offset;
  this->last_read_bytes_ = event.actual_bytes;
  this->last_read_absolute_byte_ =
      absolute_start;
  this->last_read_duration_us_ =
      event.duration_us;
  this->max_read_duration_us_ =
      std::max(
          this->max_read_duration_us_,
          event.duration_us);

  this->processed_read_count_++;
  this->accumulated_read_duration_us_ +=
      event.duration_us;
  this->average_read_duration_us_ =
      static_cast<float>(
          this->accumulated_read_duration_us_) /
      static_cast<float>(
          this->processed_read_count_);

  if (this->previous_range_valid_) {
    this->transition_count_++;

    if (absolute_start ==
        this->previous_range_end_) {
      this->sequential_count_++;
    } else if (
        absolute_start <
        this->previous_range_end_) {
      this->overlap_count_++;
    } else {
      this->jump_count_++;
    }
  }

  this->previous_range_start_ =
      absolute_start;
  this->previous_range_end_ =
      absolute_end;
  this->previous_range_valid_ = true;

  char summary[160];
  snprintf(
      summary,
      sizeof(summary),
      "LBA %" PRIu32
      " +%" PRIu32
      " | %" PRIu32
      " B | %" PRIu32 " us",
      event.lba,
      event.offset,
      event.actual_bytes,
      event.duration_us);
  this->last_read_summary_ = summary;

  if (this->log_individual_reads_) {
    ESP_LOGD(
        TAG,
        "READ10 LBA=%" PRIu32
        " offset=%" PRIu32
        " requested=%" PRIu32
        " actual=%" PRIu32
        " abs=%" PRIu64
        " duration=%" PRIu32
        " us result=%" PRId32,
        event.lba,
        event.offset,
        event.requested_bytes,
        event.actual_bytes,
        absolute_start,
        event.duration_us,
        event.result);
  }
}

void PhotonUSBMSC::finish_read_session_(
    uint32_t now_ms) {
  if (!this->read_session_active_) {
    return;
  }

  (void) now_ms;

  this->last_session_duration_ms_ =
      static_cast<uint32_t>(
          this->current_session_last_read_ms_ -
          this->current_session_started_ms_);
  this->last_session_read_count_ =
      this->current_session_read_count_;
  this->last_session_bytes_ =
      this->current_session_bytes_;

  ESP_LOGI(
      TAG,
      "READ10 session #%" PRIu32
      " ended: reads=%" PRIu32
      ", bytes=%" PRIu32
      ", activity=%" PRIu32 " ms",
      this->read_session_count_,
      this->last_session_read_count_,
      this->last_session_bytes_,
      this->last_session_duration_ms_);

  this->read_session_active_ = false;
  this->current_session_started_ms_ = 0;
  this->current_session_last_read_ms_ = 0;
  this->current_session_read_count_ = 0;
  this->current_session_bytes_ = 0;
  this->previous_range_valid_ = false;
}

void PhotonUSBMSC::reset_read_monitor_() {
  this->read_ring_read_.store(
      0, std::memory_order_relaxed);
  this->read_ring_write_.store(
      0, std::memory_order_relaxed);
  this->raw_read_count_.store(
      0, std::memory_order_relaxed);
  this->raw_byte_count_.store(
      0, std::memory_order_relaxed);
  this->dropped_read_events_.store(
      0, std::memory_order_relaxed);

  this->last_read_timestamp_ms_ = 0;
  this->last_read_lba_ = 0;
  this->last_read_offset_ = 0;
  this->last_read_bytes_ = 0;
  this->last_read_absolute_byte_ = 0;
  this->last_read_duration_us_ = 0;
  this->max_read_duration_us_ = 0;
  this->average_read_duration_us_ = 0.0f;
  this->accumulated_read_duration_us_ = 0;
  this->processed_read_count_ = 0;

  this->read_session_active_ = false;
  this->read_session_count_ = 0;
  this->current_session_started_ms_ = 0;
  this->current_session_last_read_ms_ = 0;
  this->current_session_read_count_ = 0;
  this->current_session_bytes_ = 0;
  this->last_session_duration_ms_ = 0;
  this->last_session_read_count_ = 0;
  this->last_session_bytes_ = 0;

  this->previous_range_valid_ = false;
  this->previous_range_start_ = 0;
  this->previous_range_end_ = 0;
  this->transition_count_ = 0;
  this->sequential_count_ = 0;
  this->jump_count_ = 0;
  this->overlap_count_ = 0;

  this->rate_last_update_ms_ = millis();
  this->rate_last_read_count_ = 0;
  this->rate_last_byte_count_ = 0;
  this->reads_per_second_ = 0.0f;
  this->bytes_per_second_ = 0.0f;
  this->read_last_log_ms_ = millis();

  this->read_monitor_status_ =
      this->read_monitor_enabled_
          ? "IN ATTESA"
          : "DISATTIVATO";
  this->last_read_summary_ =
      "Nessuna READ10 registrata";

  ESP_LOGI(TAG, "READ10 monitor reset");
}

void PhotonUSBMSC::update_read_monitor_() {
  if (this->read_monitor_reset_requested_.exchange(
          false, std::memory_order_acq_rel)) {
    this->reset_read_monitor_();
  }

  if (!this->read_monitor_enabled_) {
    this->read_monitor_status_ =
        "DISATTIVATO";
    return;
  }

  Read10Event event;
  while (this->pop_read_event_(event)) {
    this->process_read_event_(event);
  }

  const uint32_t now = millis();

  if (this->read_session_active_ &&
      static_cast<uint32_t>(
          now -
          this->current_session_last_read_ms_) >
          this->read_session_timeout_ms_) {
    this->finish_read_session_(now);
  }

  if (this->is_read_active()) {
    this->read_monitor_status_ =
        "READ10 ATTIVO";
  } else if (this->read_session_active_) {
    this->read_monitor_status_ =
        "SESSIONE APERTA";
  } else {
    this->read_monitor_status_ =
        "IN ATTESA";
  }

  const uint32_t elapsed =
      static_cast<uint32_t>(
          now - this->rate_last_update_ms_);

  if (elapsed >= 1000U) {
    const uint32_t current_reads =
        this->raw_read_count_.load(
            std::memory_order_relaxed);
    const uint32_t current_bytes =
        this->raw_byte_count_.load(
            std::memory_order_relaxed);

    const uint32_t delta_reads =
        current_reads -
        this->rate_last_read_count_;
    const uint32_t delta_bytes =
        current_bytes -
        this->rate_last_byte_count_;

    this->reads_per_second_ =
        static_cast<float>(delta_reads) *
        1000.0f /
        static_cast<float>(elapsed);
    this->bytes_per_second_ =
        static_cast<float>(delta_bytes) *
        1000.0f /
        static_cast<float>(elapsed);

    this->rate_last_update_ms_ = now;
    this->rate_last_read_count_ =
        current_reads;
    this->rate_last_byte_count_ =
        current_bytes;
  }

  if (this->read_log_interval_ms_ > 0 &&
      static_cast<uint32_t>(
          now - this->read_last_log_ms_) >=
          this->read_log_interval_ms_) {
    this->read_last_log_ms_ = now;

    ESP_LOGD(
        TAG,
        "READ10 monitor: state=%s reads=%" PRIu32
        " total=%.3f MB rate=%.2f r/s %.2f KiB/s"
        " last_lba=%" PRIu32
        " seq=%.1f%% jumps=%" PRIu32
        " dropped=%" PRIu32,
        this->read_monitor_status_.c_str(),
        this->get_read_count(),
        this->get_total_read_mb(),
        this->reads_per_second_,
        this->get_kib_per_second(),
        this->last_read_lba_,
        this->get_sequential_percent(),
        this->jump_count_,
        this->get_dropped_read_events());
  }
}

}  // namespace photon_usb_msc
}  // namespace esphome

#ifdef USE_PHOTON_USB_MSC_READ_MONITOR
extern "C" int32_t __real_tud_msc_read10_cb(
    uint8_t lun,
    uint32_t lba,
    uint32_t offset,
    void *buffer,
    uint32_t bufsize);

extern "C" int32_t __wrap_tud_msc_read10_cb(
    uint8_t lun,
    uint32_t lba,
    uint32_t offset,
    void *buffer,
    uint32_t bufsize) {
  const int64_t started_us =
      esp_timer_get_time();

  const int32_t result =
      __real_tud_msc_read10_cb(
          lun,
          lba,
          offset,
          buffer,
          bufsize);

  const uint32_t duration_us =
      static_cast<uint32_t>(
          esp_timer_get_time() -
          started_us);

  auto *monitor =
      esphome::photon_usb_msc::
          PhotonUSBMSC::get_global_instance();

  if (monitor != nullptr) {
    monitor->record_read10(
        lba,
        offset,
        bufsize,
        result,
        duration_us);
  }

  return result;
}
#endif
