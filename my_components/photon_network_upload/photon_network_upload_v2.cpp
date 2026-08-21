#include "photon_network_upload.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome {
namespace photon_network_upload {

static const char *const TAG_V2_UPLOAD = "photon_upload_v2";

void PhotonNetworkUpload::request_refresh_files() {
  this->refresh_pending_.store(true);
}

void PhotonNetworkUpload::request_delete_file(const std::string &filename) {
  std::string error;

  if (this->sd_card_ == nullptr) {
    error = "MicroSD non configurata";
  } else if (this->upload_active_.load()) {
    error = "Caricamento rete in corso";
  } else if (this->usb_msc_ != nullptr && !this->usb_msc_->is_app_mode()) {
    error = "MicroSD assegnata alla Photon";
  } else if (!this->sd_card_->is_mounted()) {
    error = "MicroSD non disponibile in modalita locale";
  } else if (!this->validate_filename_(filename, error)) {
  } else if (!this->sd_card_->try_lock()) {
    error = "MicroSD occupata";
  } else {
    const std::string path = this->sd_card_->get_mount_path() + "/" + filename;
    errno = 0;
    const int result = ::remove(path.c_str());
    const int saved_errno = errno;
    this->sd_card_->unlock();

    if (result == 0) {
      this->set_last_filename_(filename);
      this->clear_last_error_();
      this->set_status_("FILE ELIMINATO");
      this->refresh_pending_.store(true);
      ESP_LOGI(TAG_V2_UPLOAD, "Deleted PW0 file: %s", filename.c_str());
      return;
    }

    error = "Eliminazione fallita";
    if (saved_errno != 0) error += std::string(": ") + strerror(saved_errno);
  }

  this->error_count_.fetch_add(1U);
  this->set_last_error_(error);
  this->set_status_("ERRORE ELIMINAZIONE");
  ESP_LOGW(TAG_V2_UPLOAD, "Delete request rejected for '%s': %s",
           filename.c_str(), error.c_str());
}

}  // namespace photon_network_upload
}  // namespace esphome
