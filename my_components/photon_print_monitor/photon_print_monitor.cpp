#include "photon_print_monitor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <inttypes.h>

#include "esp_err.h"
#include "sdmmc_cmd.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_print_monitor {

static const char *const TAG = "photon_print_monitor";
static const char *const COMPONENT_VERSION = "0.1.1-fat16-fat32-map";

void PhotonPrintMonitor::setup() {
  ESP_LOGI(TAG, "Starting Photon Print Monitor v%s", COMPONENT_VERSION);

  if (this->usb_msc_ != nullptr) {
    this->usb_msc_->add_read10_listener(this);
  }

  this->reset_tracking_(false);
}

void PhotonPrintMonitor::loop() {
  const uint32_t now = millis();

  if (this->reset_requested_) {
    this->reset_requested_ = false;
    this->reset_tracking_(this->map_ready_);
  }

  if (this->analyzer_ == nullptr || !this->analyzer_->is_ready()) {
    if (this->map_ready_ || this->state_ != PrintMonitorState::WAITING_PROFILE) {
      this->reset_tracking_(false);
    }
    this->set_state_(PrintMonitorState::WAITING_PROFILE,
                     "IN ATTESA PROFILO");
    return;
  }

  const uint32_t generation = this->analyzer_->get_profile_generation();
  if (generation != this->mapped_profile_generation_) {
    this->reset_tracking_(false);
    this->mapped_profile_generation_ = generation;
  }

  if (!this->map_ready_) {
    this->set_state_(PrintMonitorState::WAITING_MAP,
                     "PREPARAZIONE MAPPA");

    const bool can_map = this->sd_card_ != nullptr &&
                         this->sd_card_->is_mounted() &&
                         this->usb_msc_ != nullptr &&
                         this->usb_msc_->is_app_mode();

    if (can_map &&
        static_cast<uint32_t>(now - this->last_map_attempt_ms_) >= 2000U) {
      this->last_map_attempt_ms_ = now;
      if (this->build_file_map_()) {
        this->map_ready_ = true;
        this->last_error_.clear();
        this->set_state_(PrintMonitorState::ARMED, "PRONTO");
      }
    }
    return;
  }

  if (this->burst_.active &&
      static_cast<uint32_t>(now - this->burst_.last_ms) >
          this->burst_gap_ms_) {
    this->finalize_burst_();
  }

  if (!this->is_tracking()) {
    if (this->usb_msc_ != nullptr && this->usb_msc_->is_usb_mode()) {
      if (this->state_ == PrintMonitorState::ARMED) {
        this->set_state_(PrintMonitorState::DETECTING,
                         "RILEVAMENTO STAMPA");
      }
    } else if (this->state_ == PrintMonitorState::DETECTING) {
      this->set_state_(PrintMonitorState::ARMED, "PRONTO");
      this->candidate_count_ = 0;
    }
  }

  if (this->state_ == PrintMonitorState::PRINTING &&
      this->current_layer_ < this->get_total_layers() &&
      this->last_layer_started_ms_ != 0) {
    const float cycle_s = this->analyzer_->get_layer_cycle_seconds(
        this->current_layer_ > 0 ? this->current_layer_ - 1U : 0U);
    const uint32_t expected_ms = static_cast<uint32_t>(
        std::max(1.0f, cycle_s) * 1000.0f + 0.5f);
    const uint32_t pause_threshold = std::max<uint32_t>(
        expected_ms + 10000U,
        static_cast<uint32_t>(expected_ms * this->pause_factor_));

    if (static_cast<uint32_t>(now - this->last_layer_started_ms_) >
        pause_threshold) {
      this->set_state_(PrintMonitorState::PAUSED, "PAUSA RILEVATA");
      ESP_LOGI(TAG, "Print pause detected at layer %" PRIu32,
               this->current_layer_);
    }
  }

  if ((this->state_ == PrintMonitorState::PRINTING ||
       this->state_ == PrintMonitorState::PAUSED) &&
      this->current_layer_ >= this->get_total_layers() &&
      this->get_remaining_seconds() == 0U) {
    this->completed_at_ms_ = now;
    this->set_state_(PrintMonitorState::COMPLETE, "STAMPA COMPLETATA");
    ESP_LOGI(TAG, "Print completed: %" PRIu32 " layers",
             this->current_layer_);
  }
}

void PhotonPrintMonitor::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon Print Monitor:");
  ESP_LOGCONFIG(TAG, "  Component version: %s", COMPONENT_VERSION);
  ESP_LOGCONFIG(TAG, "  State: %s", this->status_.c_str());
  ESP_LOGCONFIG(TAG, "  Map ready: %s", YESNO(this->map_ready_));
  ESP_LOGCONFIG(TAG, "  FAT type: %s",
                this->fat_type_ == FatType::FAT16 ? "FAT16" :
                this->fat_type_ == FatType::FAT32 ? "FAT32" : "UNKNOWN");
  ESP_LOGCONFIG(TAG, "  Map status: %s", this->map_status_.c_str());
  ESP_LOGCONFIG(TAG, "  File extents: %u",
                static_cast<unsigned>(this->file_extents_.size()));
  ESP_LOGCONFIG(TAG, "  Burst gap: %" PRIu32 " ms", this->burst_gap_ms_);
  ESP_LOGCONFIG(TAG, "  Max burst duration: %" PRIu32 " ms",
                this->max_burst_duration_ms_);
  ESP_LOGCONFIG(TAG, "  Minimum mapped bytes: %" PRIu32,
                this->min_layer_bytes_);
  ESP_LOGCONFIG(TAG, "  Dominance threshold: %u%%",
                static_cast<unsigned>(this->dominance_percent_));

  if (!this->last_error_.empty()) {
    ESP_LOGCONFIG(TAG, "  Last error: %s", this->last_error_.c_str());
  }
}

void PhotonPrintMonitor::request_reset() {
  this->reset_requested_ = true;
}

uint32_t PhotonPrintMonitor::get_total_layers() const {
  return this->analyzer_ != nullptr ? this->analyzer_->get_layer_count() : 0U;
}

float PhotonPrintMonitor::get_progress_percent() const {
  const uint32_t total = this->get_total_layers();
  if (total == 0U) {
    return 0.0f;
  }
  return std::min(100.0f,
                  this->current_layer_ * 100.0f /
                      static_cast<float>(total));
}

uint32_t PhotonPrintMonitor::get_elapsed_seconds() const {
  if (!this->is_tracking() || this->print_started_ms_ == 0U) {
    return 0U;
  }

  const uint32_t end_ms =
      this->state_ == PrintMonitorState::COMPLETE && this->completed_at_ms_ != 0U
          ? this->completed_at_ms_
          : millis();
  return static_cast<uint32_t>(end_ms - this->print_started_ms_) / 1000U;
}

uint32_t PhotonPrintMonitor::get_remaining_seconds() const {
  if (this->analyzer_ == nullptr || !this->analyzer_->is_ready()) {
    return 0U;
  }

  if (!this->is_tracking() || this->current_layer_ == 0U) {
    return static_cast<uint32_t>(
        this->analyzer_->get_estimated_print_seconds() + 0.5f);
  }

  float remaining = this->analyzer_->get_nominal_remaining_seconds_from_layer(
      this->current_layer_);

  if (this->last_layer_started_ms_ != 0U) {
    const float current_cycle = this->analyzer_->get_layer_cycle_seconds(
        this->current_layer_ - 1U);
    const float age_s = static_cast<uint32_t>(
        millis() - this->last_layer_started_ms_) /
        1000.0f;
    remaining -= std::min(age_s, std::max(0.0f, current_cycle));
  }

  if (remaining <= 0.0f) {
    return 0U;
  }
  return static_cast<uint32_t>(remaining + 0.5f);
}

uint32_t PhotonPrintMonitor::get_estimated_total_seconds() const {
  if (!this->is_tracking()) {
    return this->analyzer_ != nullptr
               ? static_cast<uint32_t>(
                     this->analyzer_->get_estimated_print_seconds() + 0.5f)
               : 0U;
  }
  return this->get_elapsed_seconds() + this->get_remaining_seconds();
}

uint32_t PhotonPrintMonitor::get_last_layer_age_ms() const {
  return this->last_layer_started_ms_ == 0U
             ? 0U
             : static_cast<uint32_t>(millis() - this->last_layer_started_ms_);
}

void PhotonPrintMonitor::on_read10_event(
    const photon_usb_msc::Read10Event &event) {
  if (!this->map_ready_ || event.actual_bytes == 0U || event.result <= 0) {
    return;
  }

  if (this->burst_.active &&
      static_cast<uint32_t>(event.timestamp_ms - this->burst_.last_ms) >
          this->burst_gap_ms_) {
    this->finalize_burst_();
  }

  if (!this->burst_.active) {
    this->start_burst_(event);
  }
  this->add_event_to_burst_(event);
}

void PhotonPrintMonitor::reset_tracking_(bool preserve_map) {
  this->burst_ = BurstAccumulator{};
  this->candidate_count_ = 0;
  this->current_layer_ = 0;
  this->print_started_ms_ = 0;
  this->last_layer_started_ms_ = 0;
  this->completed_at_ms_ = 0;
  this->detected_layer_bursts_ = 0;

  if (!preserve_map) {
    this->map_ready_ = false;
    this->file_extents_.clear();
    this->fat_type_ = FatType::UNKNOWN;
    this->fat_cache_lba_ = 0xFFFFFFFFU;
    this->map_status_ = "Mappa file non disponibile";
  }

  if (this->analyzer_ != nullptr && this->analyzer_->is_ready()) {
    this->set_state_(preserve_map && this->map_ready_
                         ? PrintMonitorState::ARMED
                         : PrintMonitorState::WAITING_MAP,
                     preserve_map && this->map_ready_ ? "PRONTO"
                                                      : "PREPARAZIONE MAPPA");
  } else {
    this->set_state_(PrintMonitorState::WAITING_PROFILE,
                     "IN ATTESA PROFILO");
  }
}

void PhotonPrintMonitor::set_state_(PrintMonitorState state,
                                    const std::string &status) {
  this->state_ = state;
  this->status_ = status;
}

void PhotonPrintMonitor::set_error_(const std::string &message) {
  this->last_error_ = message;
  this->map_status_ = message;
  this->set_state_(PrintMonitorState::ERROR, "ERRORE MONITOR");
  ESP_LOGE(TAG, "%s", message.c_str());
}

bool PhotonPrintMonitor::build_file_map_() {
  if (this->sd_card_ == nullptr || this->analyzer_ == nullptr) {
    this->set_error_("Dipendenze monitor non configurate");
    return false;
  }

  if (!this->sd_card_->try_lock()) {
    return false;
  }

  this->file_extents_.clear();
  this->fat_type_ = FatType::UNKNOWN;
  this->fat_cache_lba_ = 0xFFFFFFFFU;
  this->root_dir_start_lba_ = 0U;
  this->root_dir_sectors_ = 0U;
  this->map_status_ = "Lettura FAT16/FAT32";

  bool ok = this->detect_partition_and_bpb_();
  uint32_t first_cluster = 0;
  uint32_t file_size = 0;

  if (ok) {
    ok = this->find_file_in_root_(first_cluster, file_size);
  }
  if (ok) {
    const uint32_t expected_size = this->analyzer_->get_file_size_bytes();
    if (expected_size != 0U && file_size != expected_size) {
      char message[140];
      snprintf(message, sizeof(message),
               "Dimensione FAT/PW0 diversa: %" PRIu32 "/%" PRIu32,
               file_size, expected_size);
      this->set_error_(message);
      ok = false;
    }
  }
  if (ok) {
    ok = this->build_cluster_extents_(first_cluster, file_size);
  }

  this->sd_card_->unlock();

  if (!ok) {
    return false;
  }

  char status[160];
  snprintf(status, sizeof(status),
           "Mappa pronta: %u extent, partizione LBA %" PRIu32,
           static_cast<unsigned>(this->file_extents_.size()),
           this->partition_start_lba_);
  this->map_status_ = status;

  ESP_LOGI(TAG,
           "PW0 disk map ready: file=%s size=%" PRIu32
           " extents=%u partition=%" PRIu32,
           this->analyzer_->get_file_name().c_str(), file_size,
           static_cast<unsigned>(this->file_extents_.size()),
           this->partition_start_lba_);

  for (size_t i = 0; i < this->file_extents_.size(); i++) {
    const auto &extent = this->file_extents_[i];
    ESP_LOGD(TAG,
             "Extent %u: file=%" PRIu64 " LBA=%" PRIu32
             " sectors=%" PRIu32,
             static_cast<unsigned>(i), extent.file_offset,
             extent.start_lba, extent.sector_count);
  }
  return true;
}

bool PhotonPrintMonitor::detect_partition_and_bpb_() {
  if (!this->read_sector_(0U, this->sector_buffer_.data())) {
    this->set_error_("Impossibile leggere il settore 0 della microSD");
    return false;
  }

  uint32_t partition_start = 0U;
  uint8_t partition_type = 0U;
  const bool signature = this->sector_buffer_[510] == 0x55U &&
                         this->sector_buffer_[511] == 0xAAU;

  if (signature) {
    for (uint8_t index = 0; index < 4U; index++) {
      const uint8_t *entry = &this->sector_buffer_[446U + index * 16U];
      const uint8_t type = entry[4];
      const uint32_t start = read_u32_le_(entry + 8);
      const uint32_t sectors = read_u32_le_(entry + 12);
      const bool supported_fat_partition =
          type == 0x04U || type == 0x06U || type == 0x0EU ||
          type == 0x0BU || type == 0x0CU;
      if (supported_fat_partition && start > 0U && sectors > 0U) {
        partition_start = start;
        partition_type = type;
        break;
      }
    }
  }

  if (!this->read_sector_(partition_start, this->sector_buffer_.data())) {
    this->set_error_("Impossibile leggere il boot sector FAT");
    return false;
  }

  const uint16_t bytes_per_sector = read_u16_le_(&this->sector_buffer_[11]);
  const uint8_t sectors_per_cluster = this->sector_buffer_[13];
  const uint16_t reserved = read_u16_le_(&this->sector_buffer_[14]);
  const uint8_t fats = this->sector_buffer_[16];
  const uint16_t root_entries = read_u16_le_(&this->sector_buffer_[17]);
  const uint16_t total16 = read_u16_le_(&this->sector_buffer_[19]);
  const uint16_t fat16 = read_u16_le_(&this->sector_buffer_[22]);
  const uint32_t total32 = read_u32_le_(&this->sector_buffer_[32]);
  const uint32_t fat32 = read_u32_le_(&this->sector_buffer_[36]);
  const uint32_t root_cluster = read_u32_le_(&this->sector_buffer_[44]);
  const uint32_t total_sectors = total16 != 0U ? total16 : total32;

  ESP_LOGD(TAG,
           "FAT BPB: partition_type=0x%02X start=%" PRIu32
           " bps=%u spc=%u reserved=%u fats=%u root_entries=%u"
           " total=%" PRIu32 " fat16=%u fat32=%" PRIu32
           " root_cluster=%" PRIu32,
           partition_type, partition_start,
           static_cast<unsigned>(bytes_per_sector),
           static_cast<unsigned>(sectors_per_cluster),
           static_cast<unsigned>(reserved), static_cast<unsigned>(fats),
           static_cast<unsigned>(root_entries), total_sectors,
           static_cast<unsigned>(fat16), fat32, root_cluster);

  if (bytes_per_sector != SECTOR_SIZE ||
      !is_power_of_two_(sectors_per_cluster) ||
      sectors_per_cluster == 0U || reserved == 0U || fats == 0U ||
      total_sectors == 0U) {
    this->set_error_("Boot sector FAT non valido o settore diverso da 512 byte");
    return false;
  }

  FatType detected_type = FatType::UNKNOWN;
  uint32_t sectors_per_fat = 0U;
  uint32_t root_dir_sectors = 0U;

  if (root_entries != 0U && fat16 != 0U) {
    detected_type = FatType::FAT16;
    sectors_per_fat = fat16;
    root_dir_sectors =
        (static_cast<uint32_t>(root_entries) * 32U + SECTOR_SIZE - 1U) /
        SECTOR_SIZE;
  } else if (root_entries == 0U && fat16 == 0U && fat32 != 0U &&
             root_cluster >= 2U) {
    detected_type = FatType::FAT32;
    sectors_per_fat = fat32;
  } else {
    this->set_error_("Volume non riconosciuto come FAT16/FAT32 a 512 byte/settore");
    return false;
  }

  const uint64_t metadata_sectors =
      static_cast<uint64_t>(reserved) +
      static_cast<uint64_t>(fats) * sectors_per_fat + root_dir_sectors;
  if (metadata_sectors >= total_sectors) {
    this->set_error_("Geometria FAT non valida");
    return false;
  }

  const uint32_t data_sectors =
      total_sectors - static_cast<uint32_t>(metadata_sectors);

  this->fat_type_ = detected_type;
  this->partition_start_lba_ = partition_start;
  this->bytes_per_sector_ = bytes_per_sector;
  this->sectors_per_cluster_ = sectors_per_cluster;
  this->reserved_sectors_ = reserved;
  this->fat_count_ = fats;
  this->sectors_per_fat_ = sectors_per_fat;
  this->fat_start_lba_ = partition_start + reserved;
  this->root_dir_start_lba_ =
      this->fat_start_lba_ + static_cast<uint32_t>(fats) * sectors_per_fat;
  this->root_dir_sectors_ = root_dir_sectors;
  this->data_start_lba_ = this->root_dir_start_lba_ + root_dir_sectors;
  this->root_cluster_ = detected_type == FatType::FAT32 ? root_cluster : 0U;
  this->total_clusters_ = data_sectors / sectors_per_cluster;

  ESP_LOGI(TAG,
           "%s: partition=%" PRIu32 " spc=%u fat=%" PRIu32
           " root=%" PRIu32 " data=%" PRIu32 " clusters=%" PRIu32,
           detected_type == FatType::FAT16 ? "FAT16" : "FAT32",
           this->partition_start_lba_,
           static_cast<unsigned>(this->sectors_per_cluster_),
           this->fat_start_lba_, this->root_dir_start_lba_,
           this->data_start_lba_, this->total_clusters_);
  return true;
}

bool PhotonPrintMonitor::find_file_in_root_(uint32_t &first_cluster,
                                            uint32_t &file_size) {
  std::array<uint16_t, 260> long_name{};
  bool long_name_valid = false;
  bool reached_directory_end = false;
  const std::string wanted = this->analyzer_->get_file_name();

  auto scan_sector = [&](uint32_t lba) -> int8_t {
    if (!this->read_sector_(lba, this->sector_buffer_.data())) {
      this->set_error_("Errore lettura directory root FAT");
      return -1;
    }

    for (uint16_t offset = 0; offset < SECTOR_SIZE; offset += 32U) {
      const uint8_t *entry = &this->sector_buffer_[offset];
      const uint8_t first = entry[0];
      const uint8_t attributes = entry[11];

      if (first == 0x00U) {
        reached_directory_end = true;
        return 0;
      }
      if (first == 0xE5U) {
        long_name.fill(0U);
        long_name_valid = false;
        continue;
      }

      if (attributes == 0x0FU) {
        const uint8_t ordinal = entry[0] & 0x1FU;
        if ((entry[0] & 0x40U) != 0U) {
          long_name.fill(0U);
          long_name_valid = true;
        }
        if (ordinal == 0U || ordinal > 20U) {
          long_name_valid = false;
          continue;
        }

        static constexpr uint8_t OFFSETS[13] = {
            1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        const size_t base = static_cast<size_t>(ordinal - 1U) * 13U;
        for (uint8_t i = 0; i < 13U && base + i < long_name.size(); i++) {
          long_name[base + i] = read_u16_le_(entry + OFFSETS[i]);
        }
        continue;
      }

      std::string name;
      if (long_name_valid) {
        name = utf16_name_to_utf8_(long_name);
      }
      if (name.empty()) {
        name = decode_short_name_(entry);
      }

      long_name.fill(0U);
      long_name_valid = false;

      const bool is_volume = (attributes & 0x08U) != 0U;
      const bool is_directory = (attributes & 0x10U) != 0U;
      if (is_volume || is_directory) {
        continue;
      }

      if (equals_ignore_case_(name, wanted)) {
        first_cluster =
            (static_cast<uint32_t>(read_u16_le_(entry + 20)) << 16U) |
            read_u16_le_(entry + 26);
        file_size = read_u32_le_(entry + 28);

        if (first_cluster < 2U || file_size == 0U) {
          this->set_error_("Voce directory PW0 non valida");
          return -1;
        }

        ESP_LOGI(TAG,
                 "PW0 found in %s root: %s cluster=%" PRIu32
                 " size=%" PRIu32,
                 this->fat_type_ == FatType::FAT16 ? "FAT16" : "FAT32",
                 name.c_str(), first_cluster, file_size);
        return 1;
      }
    }
    return 0;
  };

  if (this->fat_type_ == FatType::FAT16) {
    for (uint32_t sector = 0; sector < this->root_dir_sectors_; sector++) {
      const int8_t result = scan_sector(this->root_dir_start_lba_ + sector);
      if (result > 0) {
        return true;
      }
      if (result < 0 || reached_directory_end) {
        break;
      }
    }
  } else if (this->fat_type_ == FatType::FAT32) {
    uint32_t cluster = this->root_cluster_;
    uint32_t guard = 0U;

    while (this->is_valid_data_cluster_(cluster) &&
           guard++ <= this->total_clusters_ + 2U) {
      const uint32_t cluster_lba = this->data_start_lba_ +
          (cluster - 2U) * this->sectors_per_cluster_;

      for (uint8_t sector = 0; sector < this->sectors_per_cluster_; sector++) {
        const int8_t result = scan_sector(cluster_lba + sector);
        if (result > 0) {
          return true;
        }
        if (result < 0 || reached_directory_end) {
          break;
        }
      }
      if (reached_directory_end) {
        break;
      }

      uint32_t next = 0U;
      if (!this->read_fat_entry_(cluster, next)) {
        return false;
      }
      if (next == cluster || next == 0U || this->is_bad_cluster_(next)) {
        this->set_error_("Catena directory root FAT32 non valida");
        return false;
      }
      if (this->is_end_of_chain_(next)) {
        break;
      }
      cluster = next;
    }
  }

  this->set_error_("File PW0 non trovato nella directory root FAT");
  return false;
}

bool PhotonPrintMonitor::build_cluster_extents_(uint32_t first_cluster,
                                                uint32_t file_size) {
  this->file_extents_.clear();
  this->file_extents_.reserve(16);

  uint32_t cluster = first_cluster;
  uint64_t file_offset = 0U;
  uint64_t remaining = file_size;
  uint32_t guard = 0U;

  while (remaining > 0U && this->is_valid_data_cluster_(cluster) &&
         guard++ <= this->total_clusters_ + 2U) {
    const uint32_t lba = this->data_start_lba_ +
        (cluster - 2U) * this->sectors_per_cluster_;
    const uint32_t sectors_for_file = static_cast<uint32_t>(std::min<uint64_t>(
        this->sectors_per_cluster_,
        (remaining + SECTOR_SIZE - 1U) / SECTOR_SIZE));

    if (!this->file_extents_.empty()) {
      auto &previous = this->file_extents_.back();
      const bool physically_contiguous =
          previous.start_lba + previous.sector_count == lba;
      const bool logically_contiguous =
          previous.file_offset +
              static_cast<uint64_t>(previous.sector_count) * SECTOR_SIZE ==
          file_offset;

      if (physically_contiguous && logically_contiguous) {
        previous.sector_count += sectors_for_file;
      } else {
        this->file_extents_.push_back(
            FileExtent{file_offset, lba, sectors_for_file});
      }
    } else {
      this->file_extents_.push_back(
          FileExtent{file_offset, lba, sectors_for_file});
    }

    const uint64_t cluster_bytes =
        static_cast<uint64_t>(this->sectors_per_cluster_) * SECTOR_SIZE;
    const uint64_t consumed = std::min<uint64_t>(remaining, cluster_bytes);
    remaining -= consumed;
    file_offset += cluster_bytes;

    if (remaining == 0U) {
      break;
    }

    uint32_t next = 0U;
    if (!this->read_fat_entry_(cluster, next)) {
      return false;
    }
    if (next == cluster || next == 0U || this->is_bad_cluster_(next) ||
        this->is_end_of_chain_(next)) {
      this->set_error_("Catena cluster PW0 terminata in anticipo");
      return false;
    }
    cluster = next;
  }

  if (remaining != 0U || this->file_extents_.empty()) {
    this->set_error_("Mappa cluster PW0 incompleta");
    return false;
  }
  return true;
}

bool PhotonPrintMonitor::read_sector_(uint32_t lba, uint8_t *buffer) {
  auto *card = this->sd_card_ != nullptr ? this->sd_card_->get_card() : nullptr;
  if (card == nullptr) {
    return false;
  }

  const esp_err_t result = sdmmc_read_sectors(card, buffer, lba, 1U);
  if (result != ESP_OK) {
    char message[120];
    snprintf(message, sizeof(message),
             "sdmmc_read_sectors LBA %" PRIu32 ": %s",
             lba, esp_err_to_name(result));
    this->set_error_(message);
    return false;
  }
  return true;
}

bool PhotonPrintMonitor::read_fat_entry_(uint32_t cluster,
                                         uint32_t &next_cluster) {
  const uint8_t entry_size =
      this->fat_type_ == FatType::FAT16 ? 2U : 4U;
  const uint64_t byte_offset =
      static_cast<uint64_t>(cluster) * entry_size;
  const uint32_t lba = this->fat_start_lba_ +
      static_cast<uint32_t>(byte_offset / SECTOR_SIZE);
  const uint16_t offset = static_cast<uint16_t>(byte_offset % SECTOR_SIZE);

  if (this->fat_cache_lba_ != lba) {
    if (!this->read_sector_(lba, this->fat_cache_.data())) {
      this->set_error_("Errore lettura tabella FAT");
      return false;
    }
    this->fat_cache_lba_ = lba;
  }

  if (this->fat_type_ == FatType::FAT16) {
    next_cluster = read_u16_le_(&this->fat_cache_[offset]);
  } else if (this->fat_type_ == FatType::FAT32) {
    next_cluster = read_u32_le_(&this->fat_cache_[offset]) & 0x0FFFFFFFU;
  } else {
    this->set_error_("Tipo FAT non inizializzato");
    return false;
  }
  return true;
}

bool PhotonPrintMonitor::is_valid_data_cluster_(uint32_t cluster) const {
  return cluster >= 2U && cluster <= this->total_clusters_ + 1U &&
         !this->is_end_of_chain_(cluster) &&
         !this->is_bad_cluster_(cluster);
}

bool PhotonPrintMonitor::is_end_of_chain_(uint32_t cluster) const {
  if (this->fat_type_ == FatType::FAT16) {
    return cluster >= 0xFFF8U;
  }
  if (this->fat_type_ == FatType::FAT32) {
    return cluster >= 0x0FFFFFF8U;
  }
  return true;
}

bool PhotonPrintMonitor::is_bad_cluster_(uint32_t cluster) const {
  if (this->fat_type_ == FatType::FAT16) {
    return cluster == 0xFFF7U;
  }
  if (this->fat_type_ == FatType::FAT32) {
    return cluster == 0x0FFFFFF7U;
  }
  return true;
}

bool PhotonPrintMonitor::map_disk_range_to_file_(
    uint64_t disk_start, uint32_t length, uint64_t &file_offset,
    uint32_t &mapped_length) const {
  const uint64_t disk_end = disk_start + length;

  for (const auto &extent : this->file_extents_) {
    const uint64_t extent_start =
        static_cast<uint64_t>(extent.start_lba) * SECTOR_SIZE;
    const uint64_t extent_end = extent_start +
        static_cast<uint64_t>(extent.sector_count) * SECTOR_SIZE;

    const uint64_t overlap_start = std::max(disk_start, extent_start);
    const uint64_t overlap_end = std::min(disk_end, extent_end);
    if (overlap_start < overlap_end) {
      file_offset = extent.file_offset + overlap_start - extent_start;
      mapped_length = static_cast<uint32_t>(overlap_end - overlap_start);
      return true;
    }
  }
  return false;
}

uint16_t PhotonPrintMonitor::read_u16_le_(const uint8_t *ptr) {
  return static_cast<uint16_t>(ptr[0]) |
         (static_cast<uint16_t>(ptr[1]) << 8U);
}

uint32_t PhotonPrintMonitor::read_u32_le_(const uint8_t *ptr) {
  return static_cast<uint32_t>(ptr[0]) |
         (static_cast<uint32_t>(ptr[1]) << 8U) |
         (static_cast<uint32_t>(ptr[2]) << 16U) |
         (static_cast<uint32_t>(ptr[3]) << 24U);
}

bool PhotonPrintMonitor::is_power_of_two_(uint32_t value) {
  return value != 0U && (value & (value - 1U)) == 0U;
}

std::string PhotonPrintMonitor::decode_short_name_(const uint8_t *entry) {
  std::string base;
  std::string extension;

  for (uint8_t i = 0; i < 8U && entry[i] != ' '; i++) {
    base.push_back(static_cast<char>(entry[i]));
  }
  for (uint8_t i = 8U; i < 11U && entry[i] != ' '; i++) {
    extension.push_back(static_cast<char>(entry[i]));
  }

  if (!extension.empty()) {
    base.push_back('.');
    base += extension;
  }
  return base;
}

std::string PhotonPrintMonitor::utf16_name_to_utf8_(
    const std::array<uint16_t, 260> &name) {
  std::string output;
  output.reserve(260);

  for (uint16_t value : name) {
    if (value == 0U || value == 0xFFFFU) {
      break;
    }

    if (value < 0x80U) {
      output.push_back(static_cast<char>(value));
    } else if (value < 0x800U) {
      output.push_back(static_cast<char>(0xC0U | (value >> 6U)));
      output.push_back(static_cast<char>(0x80U | (value & 0x3FU)));
    } else {
      output.push_back(static_cast<char>(0xE0U | (value >> 12U)));
      output.push_back(static_cast<char>(0x80U | ((value >> 6U) & 0x3FU)));
      output.push_back(static_cast<char>(0x80U | (value & 0x3FU)));
    }
  }
  return output;
}

bool PhotonPrintMonitor::equals_ignore_case_(const std::string &a,
                                             const std::string &b) {
  if (a.size() != b.size()) {
    return false;
  }

  for (size_t i = 0; i < a.size(); i++) {
    const unsigned char ca = static_cast<unsigned char>(a[i]);
    const unsigned char cb = static_cast<unsigned char>(b[i]);
    if (std::tolower(ca) != std::tolower(cb)) {
      return false;
    }
  }
  return true;
}

void PhotonPrintMonitor::start_burst_(
    const photon_usb_msc::Read10Event &event) {
  this->burst_ = BurstAccumulator{};
  this->burst_.active = true;
  this->burst_.started_ms = event.timestamp_ms;
  this->burst_.last_ms = event.timestamp_ms;
}

void PhotonPrintMonitor::add_event_to_burst_(
    const photon_usb_msc::Read10Event &event) {
  this->burst_.last_ms = event.timestamp_ms;
  this->burst_.read_count++;
  this->burst_.total_bytes += event.actual_bytes;

  const uint64_t disk_start =
      static_cast<uint64_t>(event.lba) * SECTOR_SIZE + event.offset;
  uint64_t file_offset = 0U;
  uint32_t mapped_length = 0U;

  if (!this->map_disk_range_to_file_(disk_start, event.actual_bytes,
                                     file_offset, mapped_length)) {
    return;
  }

  uint32_t overlap = 0U;
  const int32_t layer = this->analyzer_->find_layer_overlapping_range(
      static_cast<uint32_t>(file_offset), mapped_length, &overlap);
  if (layer < 0 || overlap == 0U) {
    return;
  }

  this->burst_.mapped_bytes += overlap;
  this->add_layer_hit_(static_cast<uint32_t>(layer) + 1U, overlap);
}

void PhotonPrintMonitor::finalize_burst_() {
  if (!this->burst_.active) {
    return;
  }

  BurstAccumulator finished = this->burst_;
  this->burst_ = BurstAccumulator{};

  const uint32_t duration =
      static_cast<uint32_t>(finished.last_ms - finished.started_ms);
  if (finished.hit_count == 0U || finished.hit_overflow ||
      finished.mapped_bytes < this->min_layer_bytes_ ||
      finished.read_count > this->max_burst_reads_ ||
      duration > this->max_burst_duration_ms_) {
    return;
  }

  LayerHit dominant{};
  for (uint8_t i = 0; i < finished.hit_count; i++) {
    if (finished.hits[i].bytes > dominant.bytes) {
      dominant = finished.hits[i];
    }
  }

  if (dominant.layer == 0U ||
      dominant.bytes * 100U <
          finished.mapped_bytes * this->dominance_percent_) {
    return;
  }

  LayerCandidate candidate{
      finished.started_ms, dominant.layer, dominant.bytes};
  this->detected_layer_bursts_++;

  ESP_LOGD(TAG,
           "Layer burst: layer=%" PRIu32 " mapped=%" PRIu32
           "/%" PRIu32 " B reads=%u duration=%" PRIu32 " ms",
           candidate.layer, dominant.bytes, finished.mapped_bytes,
           static_cast<unsigned>(finished.read_count), duration);

  this->process_candidate_(candidate);
}

void PhotonPrintMonitor::add_layer_hit_(uint32_t layer, uint32_t bytes) {
  for (uint8_t i = 0; i < this->burst_.hit_count; i++) {
    if (this->burst_.hits[i].layer == layer) {
      this->burst_.hits[i].bytes += bytes;
      return;
    }
  }

  if (this->burst_.hit_count >= MAX_LAYER_HITS) {
    this->burst_.hit_overflow = true;
    return;
  }

  this->burst_.hits[this->burst_.hit_count++] = LayerHit{layer, bytes};
}

void PhotonPrintMonitor::process_candidate_(
    const LayerCandidate &candidate) {
  const uint32_t total = this->get_total_layers();
  if (candidate.layer == 0U || candidate.layer > total) {
    return;
  }

  if (this->state_ == PrintMonitorState::COMPLETE && candidate.layer <= 2U) {
    this->reset_tracking_(true);
    this->set_state_(PrintMonitorState::DETECTING, "RILEVAMENTO STAMPA");
  }

  if (this->state_ == PrintMonitorState::PRINTING ||
      this->state_ == PrintMonitorState::PAUSED) {
    this->accept_tracked_layer_(candidate);
    return;
  }

  if (this->state_ == PrintMonitorState::ARMED) {
    this->set_state_(PrintMonitorState::DETECTING, "RILEVAMENTO STAMPA");
  }

  if (this->state_ == PrintMonitorState::DETECTING) {
    this->add_detection_candidate_(candidate);
    this->try_lock_tracking_();
  }
}

void PhotonPrintMonitor::add_detection_candidate_(
    const LayerCandidate &candidate) {
  if (this->candidate_count_ > 0U) {
    auto &last = this->candidates_[this->candidate_count_ - 1U];

    if (candidate.layer == last.layer) {
      // A layer may be prefetched and then requested again for the real cycle.
      // Keep the latest timestamp, which is the useful one for cadence locking.
      last = candidate;
      return;
    }

    if (candidate.layer < last.layer || candidate.layer > last.layer + 4U) {
      this->candidate_count_ = 0U;
    }
  }

  if (this->candidate_count_ < CANDIDATE_HISTORY) {
    this->candidates_[this->candidate_count_++] = candidate;
  } else {
    for (uint8_t i = 1U; i < CANDIDATE_HISTORY; i++) {
      this->candidates_[i - 1U] = this->candidates_[i];
    }
    this->candidates_[CANDIDATE_HISTORY - 1U] = candidate;
  }
}

void PhotonPrintMonitor::try_lock_tracking_() {
  if (this->candidate_count_ < 3U) {
    return;
  }

  for (uint8_t start = 0U; start + 2U < this->candidate_count_; start++) {
    const auto &a = this->candidates_[start];
    const auto &b = this->candidates_[start + 1U];
    const auto &c = this->candidates_[start + 2U];

    if (b.layer != a.layer + 1U || c.layer != b.layer + 1U) {
      continue;
    }

    const uint32_t interval_ab = b.timestamp_ms - a.timestamp_ms;
    const uint32_t interval_bc = c.timestamp_ms - b.timestamp_ms;
    if (!this->interval_matches_layer_(a.layer, interval_ab) ||
        !this->interval_matches_layer_(b.layer, interval_bc)) {
      continue;
    }

    const float nominal_before =
        this->analyzer_->get_nominal_seconds_before_layer(a.layer);
    const uint32_t nominal_before_ms = static_cast<uint32_t>(
        nominal_before * 1000.0f + 0.5f);

    this->print_started_ms_ =
        a.timestamp_ms >= nominal_before_ms
            ? a.timestamp_ms - nominal_before_ms
            : a.timestamp_ms;
    this->current_layer_ = c.layer;
    this->last_layer_started_ms_ = c.timestamp_ms;
    this->completed_at_ms_ = 0U;
    this->candidate_count_ = 0U;
    this->set_state_(PrintMonitorState::PRINTING, "STAMPA RILEVATA");

    ESP_LOGI(TAG,
             "Print locked at layer %" PRIu32 "/%" PRIu32
             " (intervals %.3f s, %.3f s)",
             this->current_layer_, this->get_total_layers(),
             interval_ab / 1000.0f, interval_bc / 1000.0f);
    return;
  }

  if (this->candidate_count_ > 5U) {
    const uint8_t keep = 2U;
    for (uint8_t i = 0U; i < keep; i++) {
      this->candidates_[i] =
          this->candidates_[this->candidate_count_ - keep + i];
    }
    this->candidate_count_ = keep;
  }
}

bool PhotonPrintMonitor::interval_matches_layer_(
    uint32_t layer, uint32_t interval_ms) const {
  if (this->analyzer_ == nullptr || layer == 0U) {
    return false;
  }

  const float expected_s =
      this->analyzer_->get_layer_cycle_seconds(layer - 1U);
  if (expected_s <= 0.0f) {
    return false;
  }

  const float observed_s = interval_ms / 1000.0f;
  const bool bottom = layer <= this->analyzer_->get_bottom_layer_count();
  const float tolerance = std::max(bottom ? 10.0f : 4.0f,
                                   expected_s * (bottom ? 0.30f : 0.35f));
  return observed_s >= std::max(2.0f, expected_s - tolerance) &&
         observed_s <= expected_s + tolerance;
}

void PhotonPrintMonitor::accept_tracked_layer_(
    const LayerCandidate &candidate) {
  if (candidate.layer == this->current_layer_) {
    return;
  }

  if (candidate.layer < this->current_layer_) {
    return;
  }

  if (candidate.layer > this->current_layer_ + 3U) {
    ESP_LOGW(TAG,
             "Unexpected layer jump %" PRIu32 " -> %" PRIu32
             "; returning to detection",
             this->current_layer_, candidate.layer);
    this->reset_tracking_(true);
    this->set_state_(PrintMonitorState::DETECTING, "RILEVAMENTO STAMPA");
    this->add_detection_candidate_(candidate);
    return;
  }

  const uint32_t interval = this->last_layer_started_ms_ == 0U
                                ? 0U
                                : candidate.timestamp_ms -
                                      this->last_layer_started_ms_;
  if (interval > 0U && interval < 2000U) {
    return;
  }

  const bool was_paused = this->state_ == PrintMonitorState::PAUSED;
  this->current_layer_ = candidate.layer;
  this->last_layer_started_ms_ = candidate.timestamp_ms;
  this->set_state_(PrintMonitorState::PRINTING, "STAMPA RILEVATA");

  ESP_LOGI(TAG,
           "Layer %" PRIu32 "/%" PRIu32 " from USB%s (gap %.3f s)",
           this->current_layer_, this->get_total_layers(),
           was_paused ? " - resumed" : "",
           interval / 1000.0f);
}

}  // namespace photon_print_monitor
}  // namespace esphome
