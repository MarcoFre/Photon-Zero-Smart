#include "photon_sd_card.h"

#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <limits>
#include <sys/stat.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_sd_card {

static const char *const TAG_V2_CATALOG = "photon_sd_catalog";
static constexpr uint32_t CATALOG_SCAN_INTERVAL_MS = 1000U;

static std::string lower_copy_(const std::string &value) {
  std::string out = value;
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

static bool same_catalog_(const std::vector<PW0FileEntry> &a,
                          const std::vector<PW0FileEntry> &b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i].name != b[i].name ||
        a[i].size != b[i].size ||
        a[i].mtime != b[i].mtime) {
      return false;
    }
  }
  return true;
}

uint32_t PhotonSDCard::get_pw0_generation() {
  this->refresh_pw0_catalog_();
  return this->pw0_generation_;
}

std::string PhotonSDCard::get_pw0_name(uint32_t index) {
  this->refresh_pw0_catalog_();
  if (index >= this->pw0_files_.size()) return {};
  return this->pw0_files_[index].name;
}

uint32_t PhotonSDCard::get_pw0_size(uint32_t index) {
  this->refresh_pw0_catalog_();
  if (index >= this->pw0_files_.size()) return 0U;
  return this->pw0_files_[index].size;
}

bool PhotonSDCard::refresh_pw0_catalog_() {
  if (!this->app_mounted_) {
    // Keep the last known catalog while ownership is temporarily on USB.
    return this->pw0_catalog_initialized_;
  }

  const uint32_t now = millis();
  if (this->pw0_catalog_initialized_ &&
      static_cast<uint32_t>(now - this->last_pw0_catalog_scan_ms_) <
          CATALOG_SCAN_INTERVAL_MS) {
    return true;
  }

  if (!this->try_lock()) {
    return this->pw0_catalog_initialized_;
  }

  std::vector<PW0FileEntry> fresh;
  DIR *dir = opendir(this->mount_path_.c_str());
  if (dir == nullptr) {
    this->unlock();
    return this->pw0_catalog_initialized_;
  }

  struct dirent *entry = nullptr;
  while ((entry = readdir(dir)) != nullptr) {
    const std::string name(entry->d_name);
    if (name == "." || name == ".." || !this->has_pw0_extension_(name)) {
      continue;
    }

    const std::string path = this->mount_path_ + "/" + name;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) continue;
    if ((st.st_mode & S_IFMT) == S_IFDIR) continue;

    PW0FileEntry item;
    item.name = name;
    const uint64_t raw_size = st.st_size < 0 ? 0U : static_cast<uint64_t>(st.st_size);
    item.size = raw_size > std::numeric_limits<uint32_t>::max()
                    ? std::numeric_limits<uint32_t>::max()
                    : static_cast<uint32_t>(raw_size);
    item.mtime = st.st_mtime < 0 ? 0U : static_cast<uint32_t>(st.st_mtime);
    fresh.emplace_back(std::move(item));
  }

  closedir(dir);
  this->unlock();

  // Newest files first. Ties are deterministic by case-insensitive name.
  std::sort(fresh.begin(), fresh.end(), [](const PW0FileEntry &a,
                                           const PW0FileEntry &b) {
    if (a.mtime != b.mtime) return a.mtime > b.mtime;
    return lower_copy_(a.name) < lower_copy_(b.name);
  });

  const bool changed = !this->pw0_catalog_initialized_ ||
                       !same_catalog_(this->pw0_files_, fresh);
  this->pw0_files_.swap(fresh);
  this->pw0_catalog_initialized_ = true;
  this->last_pw0_catalog_scan_ms_ = now;

  if (changed) {
    this->pw0_generation_++;
    ESP_LOGD(TAG_V2_CATALOG, "PW0 archive generation %lu: %u file(s)",
             static_cast<unsigned long>(this->pw0_generation_),
             static_cast<unsigned>(this->pw0_files_.size()));
  }

  return true;
}

}  // namespace photon_sd_card
}  // namespace esphome
