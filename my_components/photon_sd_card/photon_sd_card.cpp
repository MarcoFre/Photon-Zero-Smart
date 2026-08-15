#include "photon_sd_card.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <inttypes.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_vfs_fat.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_sd_card {

static const char *const TAG = "photon_sd_card";
static const char *const COMPONENT_VERSION = "0.2.1";
static constexpr spi_host_device_t SD_SPI_HOST = SPI3_HOST;

void PhotonSDCard::setup() {
  ESP_LOGI(TAG, "Starting Photon SD card component v%s", COMPONENT_VERSION);
  this->initialize_card();
}

void PhotonSDCard::loop() {
  const uint32_t now = millis();

  if (!this->card_initialized_) {
    if (now - this->last_init_attempt_ms_ >= this->retry_interval_ms_) {
      this->initialize_card();
    }
    return;
  }

  if (this->app_mounted_ && !this->is_busy() &&
      (this->refresh_requested_.exchange(false) ||
       now - this->last_refresh_ms_ >= this->refresh_interval_ms_)) {
    this->refresh();
  }
}

void PhotonSDCard::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon SD Card:");
  ESP_LOGCONFIG(TAG, "  Component version: %s", COMPONENT_VERSION);
  ESP_LOGCONFIG(TAG, "  Architecture: raw SDSPI + external FAT owner");

#ifdef CONFIG_VFS_SUPPORT_IO
  ESP_LOGCONFIG(TAG, "  VFS basic I/O: ENABLED");
#else
  ESP_LOGCONFIG(TAG, "  VFS basic I/O: DISABLED");
#endif

#ifdef CONFIG_VFS_SUPPORT_DIR
  ESP_LOGCONFIG(TAG, "  VFS directory functions: ENABLED");
#else
  ESP_LOGCONFIG(TAG, "  VFS directory functions: DISABLED");
#endif

#if defined(CONFIG_FATFS_LFN_HEAP)
  ESP_LOGCONFIG(TAG, "  FAT long filenames: ENABLED (heap)");
#elif defined(CONFIG_FATFS_LFN_STACK)
  ESP_LOGCONFIG(TAG, "  FAT long filenames: ENABLED (stack)");
#else
  ESP_LOGCONFIG(TAG, "  FAT long filenames: DISABLED (8.3 only)");
#endif

#ifdef CONFIG_FATFS_MAX_LFN
  ESP_LOGCONFIG(TAG, "  FAT maximum filename length: %d",
                CONFIG_FATFS_MAX_LFN);
#endif

#ifdef CONFIG_FATFS_API_ENCODING_UTF_8
  ESP_LOGCONFIG(TAG, "  FAT API filename encoding: UTF-8");
#else
  ESP_LOGCONFIG(TAG, "  FAT API filename encoding: ANSI/OEM");
#endif

  ESP_LOGCONFIG(TAG, "  Mount path: %s", this->mount_path_.c_str());
  ESP_LOGCONFIG(TAG, "  SPI host: SPI3_HOST");
  ESP_LOGCONFIG(TAG, "  MOSI: GPIO%u",
                static_cast<unsigned int>(this->mosi_pin_));
  ESP_LOGCONFIG(TAG, "  MISO: GPIO%u",
                static_cast<unsigned int>(this->miso_pin_));
  ESP_LOGCONFIG(TAG, "  CLK: GPIO%u",
                static_cast<unsigned int>(this->clk_pin_));
  ESP_LOGCONFIG(TAG, "  CS: GPIO%u",
                static_cast<unsigned int>(this->cs_pin_));
  ESP_LOGCONFIG(TAG, "  Frequency: %" PRIu32 " kHz",
                this->frequency_khz_);
  ESP_LOGCONFIG(TAG, "  Raw card initialized: %s",
                YESNO(this->card_initialized_));
  ESP_LOGCONFIG(TAG, "  Mounted to application: %s",
                YESNO(this->app_mounted_));
  ESP_LOGCONFIG(TAG, "  Shared access lock active: %s",
                YESNO(this->is_busy()));

  if (this->card_initialized_) {
    ESP_LOGCONFIG(TAG, "  Card: %s", this->card_name_.c_str());
    ESP_LOGCONFIG(TAG, "  Raw capacity: %.2f MB", this->get_total_mb());
  }

  if (this->app_mounted_) {
    ESP_LOGCONFIG(TAG, "  Free: %.2f MB", this->get_free_mb());
    ESP_LOGCONFIG(TAG, "  Files: %" PRIu32, this->file_count_);
    ESP_LOGCONFIG(TAG, "  PW0 files: %" PRIu32, this->pw0_count_);
  }

  if (!this->last_error_.empty()) {
    ESP_LOGCONFIG(TAG, "  Last error: %s", this->last_error_.c_str());
  }
}

bool PhotonSDCard::initialize_bus_() {
  if (this->bus_initialized_) {
    return true;
  }

  spi_bus_config_t bus_config{};
  bus_config.mosi_io_num = static_cast<int>(this->mosi_pin_);
  bus_config.miso_io_num = static_cast<int>(this->miso_pin_);
  bus_config.sclk_io_num = static_cast<int>(this->clk_pin_);
  bus_config.quadwp_io_num = -1;
  bus_config.quadhd_io_num = -1;
  bus_config.max_transfer_sz = 16 * 1024;

  const esp_err_t result =
      spi_bus_initialize(SD_SPI_HOST, &bus_config, SDSPI_DEFAULT_DMA);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("spi_bus_initialize: ") + esp_err_to_name(result));
    ESP_LOGE(TAG, "%s", this->last_error_.c_str());
    return false;
  }

  this->bus_initialized_ = true;
  ESP_LOGI(TAG, "SPI3 bus initialized for raw microSD access");
  return true;
}

bool PhotonSDCard::initialize_card() {
  this->last_init_attempt_ms_ = millis();

  if (this->card_initialized_) {
    return true;
  }

  this->last_error_.clear();

  if (!this->initialize_bus_()) {
    return false;
  }

  sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot_config.gpio_cs = static_cast<gpio_num_t>(this->cs_pin_);
  slot_config.host_id = SD_SPI_HOST;

  esp_err_t result =
      sdspi_host_init_device(&slot_config, &this->sdspi_handle_);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("sdspi_host_init_device: ") + esp_err_to_name(result));
    ESP_LOGW(TAG, "%s", this->last_error_.c_str());
    this->release_raw_resources_();
    return false;
  }

  this->device_initialized_ = true;

  this->host_ = SDSPI_HOST_DEFAULT();
  this->host_.slot = this->sdspi_handle_;
  this->host_.max_freq_khz = this->frequency_khz_;
  this->host_.unaligned_multi_block_rw_max_chunk_size = 8;

  result = sdmmc_card_init(&this->host_, &this->card_storage_);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("sdmmc_card_init: ") + esp_err_to_name(result));
    ESP_LOGW(TAG, "%s", this->last_error_.c_str());
    this->release_raw_resources_();
    return false;
  }

  this->card_initialized_ = true;

  const size_t name_length =
      strnlen(this->card_storage_.cid.name,
              sizeof(this->card_storage_.cid.name));
  this->card_name_.assign(this->card_storage_.cid.name, name_length);

  if (this->card_name_.empty()) {
    this->card_name_ = "Senza nome";
  }

  this->total_bytes_ =
      static_cast<uint64_t>(this->card_storage_.csd.capacity) *
      static_cast<uint64_t>(this->card_storage_.csd.sector_size);

  this->file_list_ = "In attesa del gestore USB MSC";

  ESP_LOGI(TAG, "Raw microSD initialized successfully");
  sdmmc_card_print_info(stdout, &this->card_storage_);
  return true;
}

bool PhotonSDCard::mount_card() {
  // Kept so the user's existing "rimonta" button does not fail compilation.
  // FAT mounting is performed only by photon_usb_msc.
  return this->initialize_card();
}

void PhotonSDCard::unmount_card() {
  ESP_LOGW(TAG,
           "unmount_card() ignored: ownership is managed by photon_usb_msc");
}

void PhotonSDCard::release_raw_resources_() {
  this->card_initialized_ = false;
  this->app_mounted_ = false;

  if (this->device_initialized_) {
    const esp_err_t remove_result =
        sdspi_host_remove_device(this->sdspi_handle_);

    if (remove_result != ESP_OK) {
      ESP_LOGW(TAG, "sdspi_host_remove_device failed: %s",
               esp_err_to_name(remove_result));
    }

    this->device_initialized_ = false;
    this->sdspi_handle_ = -1;
  }

  if (this->bus_initialized_) {
    const esp_err_t bus_result = spi_bus_free(SD_SPI_HOST);

    if (bus_result != ESP_OK) {
      ESP_LOGW(TAG, "spi_bus_free failed: %s",
               esp_err_to_name(bus_result));
    }

    this->bus_initialized_ = false;
  }

  this->card_name_ = "Non disponibile";
  this->clear_app_data_("MicroSD non inizializzata");
}

void PhotonSDCard::set_app_mounted(bool mounted) {
  if (this->app_mounted_ == mounted) {
    if (mounted) {
      this->refresh_requested_.store(true);
    }
    return;
  }

  this->app_mounted_ = mounted;

  if (mounted) {
    ESP_LOGI(TAG, "microSD ownership returned to ESPHome");
    this->last_error_.clear();
    // The MSC component may still hold the shared lock while completing
    // the ownership transition. Defer the scan to the main loop.
    this->refresh_requested_.store(true);
  } else {
    this->refresh_requested_.store(false);
    ESP_LOGI(TAG, "microSD ownership transferred to USB host");
    this->clear_app_data_("MicroSD esposta tramite USB");
  }
}

void PhotonSDCard::clear_app_data_(const std::string &message) {
  this->free_bytes_ = 0;
  this->file_count_ = 0;
  this->pw0_count_ = 0;
  this->file_list_ = message;
}

bool PhotonSDCard::update_space_info_() {
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;

  const esp_err_t result = esp_vfs_fat_info(
      this->mount_path_.c_str(), &total_bytes, &free_bytes);

  if (result != ESP_OK) {
    this->set_error_(
        std::string("esp_vfs_fat_info: ") + esp_err_to_name(result));
    ESP_LOGW(TAG, "%s", this->last_error_.c_str());
    return false;
  }

  this->total_bytes_ = total_bytes;
  this->free_bytes_ = free_bytes;
  return true;
}

bool PhotonSDCard::has_pw0_extension_(const std::string &name) const {
  if (name.size() < 4) {
    return false;
  }

  std::string extension = name.substr(name.size() - 4);
  std::transform(
      extension.begin(), extension.end(), extension.begin(),
      [](unsigned char value) {
        return static_cast<char>(std::tolower(value));
      });

  return extension == ".pw0";
}

bool PhotonSDCard::scan_root_() {
  DIR *directory = opendir(this->mount_path_.c_str());

  if (directory == nullptr) {
    this->set_error_(
        std::string("opendir: ") + std::strerror(errno));
    ESP_LOGW(TAG, "%s", this->last_error_.c_str());
    return false;
  }

  uint32_t file_count = 0;
  uint32_t pw0_count = 0;
  std::string pw0_list;

  struct dirent *entry = nullptr;

  while ((entry = readdir(directory)) != nullptr) {
    const std::string name(entry->d_name);

    if (name.empty() || name == "." || name == "..") {
      continue;
    }

    char full_path[512];
    const int written = snprintf(
        full_path, sizeof(full_path), "%s/%s",
        this->mount_path_.c_str(), name.c_str());

    if (written < 0 ||
        static_cast<size_t>(written) >= sizeof(full_path)) {
      ESP_LOGW(TAG, "Skipping path that is too long: %s", name.c_str());
      continue;
    }

    struct stat file_info {};
    if (stat(full_path, &file_info) != 0) {
      ESP_LOGW(TAG, "Unable to stat %s", full_path);
      continue;
    }

    if (!S_ISREG(file_info.st_mode)) {
      continue;
    }

    file_count++;

    if (this->has_pw0_extension_(name)) {
      pw0_count++;

      if (!pw0_list.empty()) {
        pw0_list += "\n";
      }

      pw0_list += name;
    }
  }

  closedir(directory);

  this->file_count_ = file_count;
  this->pw0_count_ = pw0_count;
  this->file_list_ =
      pw0_list.empty() ? "Nessun file .pw0" : pw0_list;

  return true;
}

bool PhotonSDCard::refresh() {
  if (!this->app_mounted_) {
    this->set_error_("MicroSD non disponibile localmente");
    return false;
  }

  if (!this->try_lock()) {
    this->refresh_requested_.store(true);
    return false;
  }

  const bool result = this->refresh_unlocked_();
  this->unlock();
  return result;
}

bool PhotonSDCard::refresh_unlocked_() {
  if (!this->app_mounted_) {
    this->set_error_("MicroSD non disponibile localmente");
    return false;
  }

  this->last_refresh_ms_ = millis();

  const bool space_ok = this->update_space_info_();
  const bool scan_ok = this->scan_root_();

  if (space_ok && scan_ok) {
    this->last_error_.clear();

    ESP_LOGI(TAG,
             "SD refresh: %.2f MB total, %.2f MB free, "
             "%" PRIu32 " files, %" PRIu32 " PW0",
             this->get_total_mb(), this->get_free_mb(),
             this->file_count_, this->pw0_count_);
    return true;
  }

  return false;
}

bool PhotonSDCard::run_read_write_test() {
  if (!this->app_mounted_) {
    this->test_result_ =
        "ERRORE: microSD controllata dalla porta USB";
    this->set_error_(this->test_result_);
    return false;
  }

  if (!this->try_lock()) {
    this->test_result_ = "ERRORE: microSD occupata";
    this->set_error_(this->test_result_);
    return false;
  }

  const std::string test_path =
      this->mount_path_ + "/PTEST.TXT";

  static constexpr char TEST_DATA[] =
      "Photon Zero Smart - test microSD OK\n";

  FILE *output = fopen(test_path.c_str(), "wb");

  if (output == nullptr) {
    this->test_result_ =
        std::string("ERRORE scrittura: ") + std::strerror(errno);
    this->set_error_(this->test_result_);
    this->unlock();
    return false;
  }

  const size_t expected_length = sizeof(TEST_DATA) - 1;
  const size_t written =
      fwrite(TEST_DATA, 1, expected_length, output);
  const int close_result = fclose(output);

  if (written != expected_length || close_result != 0) {
    this->test_result_ = "ERRORE: scrittura incompleta";
    this->set_error_(this->test_result_);
    unlink(test_path.c_str());
    this->unlock();
    return false;
  }

  FILE *input = fopen(test_path.c_str(), "rb");

  if (input == nullptr) {
    this->test_result_ =
        std::string("ERRORE lettura: ") + std::strerror(errno);
    this->set_error_(this->test_result_);
    unlink(test_path.c_str());
    this->unlock();
    return false;
  }

  char buffer[sizeof(TEST_DATA)]{};
  const size_t read =
      fread(buffer, 1, expected_length, input);
  fclose(input);

  const bool matches =
      read == expected_length &&
      std::memcmp(buffer, TEST_DATA, expected_length) == 0;

  unlink(test_path.c_str());

  if (!matches) {
    this->test_result_ = "ERRORE: contenuto letto non valido";
    this->set_error_(this->test_result_);
    this->unlock();
    return false;
  }

  this->test_result_ = "OK: scrittura e lettura riuscite";
  this->last_error_.clear();

  ESP_LOGI(TAG, "microSD read/write test completed successfully");
  this->refresh_unlocked_();
  this->unlock();
  return true;
}

void PhotonSDCard::set_error_(const std::string &message) {
  this->last_error_ = message;
}

}  // namespace photon_sd_card
}  // namespace esphome
