#include "photon_network_upload.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <inttypes.h>
#include <memory>
#include <new>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_err.h"
#include "esp_vfs_fat.h"

#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_network_upload {

static const char *const TAG = "photon_network_upload";
static const char *const COMPONENT_VERSION = "0.1.1";
static constexpr uint32_t SPACE_RESERVE_BYTES = 1024U * 1024U;
static constexpr size_t MAX_QUERY_LENGTH = 384;
static constexpr size_t MAX_ENCODED_FILENAME_LENGTH = 300;
static constexpr size_t MAX_FILENAME_LENGTH = 180;

static const char UPLOAD_PAGE[] = R"HTML(
<!doctype html><html lang="it"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Photon Zero - Caricamento file</title>
<style>
:root{color-scheme:dark;font-family:system-ui,-apple-system,Segoe UI,sans-serif}
body{margin:0;background:#05070b;color:#fff;display:grid;place-items:center;min-height:100vh}
main{width:min(620px,calc(100% - 32px));background:#101722;border:1px solid #26364d;border-radius:24px;padding:24px;box-sizing:border-box}
h1{margin:0 0 5px;font-size:25px}.sub{color:#70809a;font-size:12px;letter-spacing:.12em;margin-bottom:24px}
.panel{background:#0a1019;border:1px solid #26364d;border-radius:18px;padding:18px;margin-top:14px}
input[type=file],input[type=password]{width:100%;box-sizing:border-box;margin-top:10px;padding:12px;border-radius:12px;border:1px solid #34465f;background:#070b11;color:#fff}
button{width:100%;margin-top:16px;padding:15px;border:0;border-radius:14px;background:#246bfd;color:#fff;font-weight:700;font-size:16px;cursor:pointer}
button:disabled{opacity:.45;cursor:not-allowed}progress{width:100%;height:16px;margin-top:16px}
#message{min-height:24px;margin-top:12px;color:#aab4c3}.ok{color:#39e58c!important}.err{color:#ff6374!important}
.small{font-size:12px;color:#7c8798;line-height:1.5}.row{display:flex;justify-content:space-between;gap:16px;margin-top:8px}.value{color:#dce7f7;text-align:right}
</style></head><body><main>
<h1>PHOTON ZERO</h1><div class="sub">CARICAMENTO FILE VIA RETE</div>
<div class="panel"><strong>Seleziona un file .pw0</strong>
<input id="file" type="file" accept=".pw0,application/octet-stream">
<input id="token" type="password" placeholder="Token di caricamento (se configurato)">
<button id="send">CARICA SULLA MICROSD</button>
<progress id="progress" value="0" max="100"></progress><div id="message"></div></div>
<div class="panel small"><div class="row"><span>Stato controller</span><span class="value" id="status">--</span></div>
<div class="row"><span>Ultimo file</span><span class="value" id="lastfile">--</span></div>
<div class="row"><span>Modalità richiesta</span><span class="value">MicroSD locale</span></div></div>
<p class="small">Durante il caricamento la porta USB è bloccata. Al termine il file diventa visibile a ESPHome; potrai poi usare “Mostra alla Photon”.</p>
<script>
const f=document.getElementById('file'),t=document.getElementById('token'),b=document.getElementById('send'),p=document.getElementById('progress'),m=document.getElementById('message');
async function state(){try{const r=await fetch('/status',{cache:'no-store'}),j=await r.json();document.getElementById('status').textContent=j.status;document.getElementById('lastfile').textContent=j.last_filename;}catch(e){}}
setInterval(state,1500);state();
b.onclick=()=>{const file=f.files[0];m.className='';if(!file){m.textContent='Seleziona prima un file .pw0';m.className='err';return}if(!file.name.toLowerCase().endsWith('.pw0')){m.textContent='Sono accettati solo file .pw0';m.className='err';return}
const x=new XMLHttpRequest();x.open('POST','/upload?name='+encodeURIComponent(file.name));x.setRequestHeader('Content-Type','application/octet-stream');if(t.value)x.setRequestHeader('X-Photon-Token',t.value);
x.upload.onprogress=e=>{if(e.lengthComputable)p.value=Math.round(e.loaded*100/e.total)};x.onload=()=>{b.disabled=false;if(x.status>=200&&x.status<300){p.value=100;m.textContent=x.responseText||'Caricamento completato';m.className='ok';f.value=''}else{m.textContent=x.responseText||('Errore HTTP '+x.status);m.className='err'}state()};x.onerror=()=>{b.disabled=false;m.textContent='Connessione interrotta';m.className='err';state()};
b.disabled=true;p.value=0;m.textContent='Caricamento in corso…';x.send(file)};
</script></main></body></html>
)HTML";

void PhotonNetworkUpload::setup() {
  ESP_LOGI(TAG, "Starting Photon network upload component v%s",
           COMPONENT_VERSION);

  this->state_mutex_ = xSemaphoreCreateMutex();
  if (this->state_mutex_ == nullptr) {
    ESP_LOGE(TAG, "Unable to create state mutex");
    this->mark_failed();
    return;
  }

  if (this->sd_card_ == nullptr || this->usb_msc_ == nullptr) {
    this->set_last_error_("Dipendenze microSD/USB non configurate");
    this->mark_failed();
    return;
  }

  this->set_status_("ATTESA RETE");
}

void PhotonNetworkUpload::loop() {
  if (this->refresh_pending_.exchange(false)) {
    this->sd_card_->refresh();
  }

  if (this->server_ == nullptr && network::is_connected()) {
    this->start_server_();
  }
}

void PhotonNetworkUpload::on_shutdown() {
  this->stop_server_();
}

void PhotonNetworkUpload::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon Network Upload:");
  ESP_LOGCONFIG(TAG, "  Component version: %s", COMPONENT_VERSION);
  ESP_LOGCONFIG(TAG, "  HTTP port: %u", static_cast<unsigned>(this->port_));
  ESP_LOGCONFIG(TAG, "  Max upload: %.1f MB",
                static_cast<float>(this->max_upload_size_) / 1048576.0f);
  ESP_LOGCONFIG(TAG, "  Buffer: %" PRIu32 " bytes", this->buffer_size_);
  ESP_LOGCONFIG(TAG, "  Overwrite existing: %s", YESNO(this->overwrite_existing_));
  ESP_LOGCONFIG(TAG, "  Token protection: %s", YESNO(!this->upload_token_.empty()));
  ESP_LOGCONFIG(TAG, "  Server running: %s", YESNO(this->server_ != nullptr));
}

float PhotonNetworkUpload::get_progress_percent() const {
  const uint32_t expected = this->expected_bytes_.load();
  if (expected == 0) return 0.0f;
  const uint32_t received = this->received_bytes_.load();
  return std::min(100.0f, 100.0f * static_cast<float>(received) /
                               static_cast<float>(expected));
}

float PhotonNetworkUpload::get_received_mb() const {
  return static_cast<float>(this->received_bytes_.load()) / 1048576.0f;
}

float PhotonNetworkUpload::get_expected_mb() const {
  return static_cast<float>(this->expected_bytes_.load()) / 1048576.0f;
}

std::string PhotonNetworkUpload::get_status() const {
  if (this->state_mutex_ == nullptr) return this->status_;
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  const std::string value = this->status_;
  xSemaphoreGive(this->state_mutex_);
  return value;
}

std::string PhotonNetworkUpload::get_last_filename() const {
  if (this->state_mutex_ == nullptr) return this->last_filename_;
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  const std::string value = this->last_filename_;
  xSemaphoreGive(this->state_mutex_);
  return value;
}

std::string PhotonNetworkUpload::get_last_error() const {
  if (this->state_mutex_ == nullptr) return this->last_error_;
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  const std::string value = this->last_error_;
  xSemaphoreGive(this->state_mutex_);
  return value;
}

bool PhotonNetworkUpload::start_server_() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = this->port_;
  config.ctrl_port = 32769;
  config.max_uri_handlers = 3;
  config.max_open_sockets = 4;
  config.stack_size = 8192;
  config.lru_purge_enable = true;
  config.recv_wait_timeout = 30;
  config.send_wait_timeout = 15;

  const esp_err_t start_result = httpd_start(&this->server_, &config);
  if (start_result != ESP_OK) {
    this->server_ = nullptr;
    const std::string error =
        std::string("Avvio server HTTP: ") + esp_err_to_name(start_result);
    this->set_last_error_(error);
    this->set_status_("ERRORE SERVER HTTP");
    ESP_LOGE(TAG, "%s", error.c_str());
    return false;
  }

  httpd_uri_t root{};
  root.uri = "/";
  root.method = HTTP_GET;
  root.handler = &PhotonNetworkUpload::root_handler_;
  root.user_ctx = this;

  httpd_uri_t status{};
  status.uri = "/status";
  status.method = HTTP_GET;
  status.handler = &PhotonNetworkUpload::status_handler_;
  status.user_ctx = this;

  httpd_uri_t upload{};
  upload.uri = "/upload";
  upload.method = HTTP_POST;
  upload.handler = &PhotonNetworkUpload::upload_handler_;
  upload.user_ctx = this;

  if (httpd_register_uri_handler(this->server_, &root) != ESP_OK ||
      httpd_register_uri_handler(this->server_, &status) != ESP_OK ||
      httpd_register_uri_handler(this->server_, &upload) != ESP_OK) {
    this->set_last_error_("Registrazione endpoint HTTP fallita");
    this->stop_server_();
    this->set_status_("ERRORE SERVER HTTP");
    return false;
  }

  this->clear_last_error_();
  this->set_status_("PRONTO AL CARICAMENTO");
  ESP_LOGI(TAG, "Upload page available on HTTP port %u",
           static_cast<unsigned>(this->port_));
  return true;
}

void PhotonNetworkUpload::stop_server_() {
  if (this->server_ == nullptr) return;
  httpd_stop(this->server_);
  this->server_ = nullptr;
  this->set_status_("SERVER ARRESTATO");
}

esp_err_t PhotonNetworkUpload::root_handler_(httpd_req_t *request) {
  auto *self = static_cast<PhotonNetworkUpload *>(request->user_ctx);
  return self == nullptr ? ESP_FAIL : self->handle_root_(request);
}

esp_err_t PhotonNetworkUpload::status_handler_(httpd_req_t *request) {
  auto *self = static_cast<PhotonNetworkUpload *>(request->user_ctx);
  return self == nullptr ? ESP_FAIL : self->handle_status_(request);
}

esp_err_t PhotonNetworkUpload::upload_handler_(httpd_req_t *request) {
  auto *self = static_cast<PhotonNetworkUpload *>(request->user_ctx);
  return self == nullptr ? ESP_FAIL : self->handle_upload_(request);
}

esp_err_t PhotonNetworkUpload::handle_root_(httpd_req_t *request) {
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, UPLOAD_PAGE, HTTPD_RESP_USE_STRLEN);
}

esp_err_t PhotonNetworkUpload::handle_status_(httpd_req_t *request) {
  const std::string status = this->json_escape_(this->get_status());
  const std::string filename = this->json_escape_(this->get_last_filename());
  const std::string error = this->json_escape_(this->get_last_error());

  char json[768];
  snprintf(json, sizeof(json),
           "{\"status\":\"%s\",\"active\":%s,"
           "\"progress\":%.1f,\"received_bytes\":%" PRIu32 ","
           "\"expected_bytes\":%" PRIu32 ",\"last_filename\":\"%s\","
           "\"last_error\":\"%s\",\"success_count\":%" PRIu32 ","
           "\"error_count\":%" PRIu32 "}",
           status.c_str(), this->is_upload_active() ? "true" : "false",
           this->get_progress_percent(), this->received_bytes_.load(),
           this->expected_bytes_.load(), filename.c_str(), error.c_str(),
           this->success_count_.load(), this->error_count_.load());

  httpd_resp_set_type(request, "application/json; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, json);
}

bool PhotonNetworkUpload::authorize_(httpd_req_t *request) const {
  if (this->upload_token_.empty()) return true;

  const size_t length =
      httpd_req_get_hdr_value_len(request, "X-Photon-Token");
  if (length == 0 || length > 256) return false;

  std::unique_ptr<char[]> value(new (std::nothrow) char[length + 1]);
  if (!value) return false;

  if (httpd_req_get_hdr_value_str(request, "X-Photon-Token",
                                  value.get(), length + 1) != ESP_OK) {
    return false;
  }

  return this->upload_token_ == value.get();
}

bool PhotonNetworkUpload::extract_filename_(httpd_req_t *request,
                                             std::string &filename,
                                             std::string &error) const {
  const size_t query_length = httpd_req_get_url_query_len(request);
  if (query_length == 0 || query_length >= MAX_QUERY_LENGTH) {
    error = "Nome file mancante o troppo lungo";
    return false;
  }

  char query[MAX_QUERY_LENGTH]{};
  if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK) {
    error = "Impossibile leggere il nome del file";
    return false;
  }

  char encoded[MAX_ENCODED_FILENAME_LENGTH]{};
  if (httpd_query_key_value(query, "name", encoded, sizeof(encoded)) != ESP_OK) {
    error = "Parametro name mancante";
    return false;
  }

  filename = this->percent_decode_(encoded);
  return this->validate_filename_(filename, error);
}

bool PhotonNetworkUpload::validate_filename_(const std::string &filename,
                                              std::string &error) const {
  if (filename.empty() || filename.size() > MAX_FILENAME_LENGTH) {
    error = "Nome file non valido";
    return false;
  }

  if (filename == "." || filename == ".." ||
      filename.find('/') != std::string::npos ||
      filename.find('\\') != std::string::npos ||
      filename.find("..") != std::string::npos) {
    error = "Il nome file contiene un percorso non consentito";
    return false;
  }

  for (unsigned char value : filename) {
    if (value < 0x20 || value == 0x7F) {
      error = "Il nome file contiene caratteri non consentiti";
      return false;
    }
  }

  if (!this->has_pw0_extension_(filename)) {
    error = "Sono accettati solo file .pw0";
    return false;
  }

  return true;
}

bool PhotonNetworkUpload::has_pw0_extension_(const std::string &filename) const {
  if (filename.size() < 4) return false;
  std::string extension = filename.substr(filename.size() - 4);
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char value) {
                   return static_cast<char>(std::tolower(value));
                 });
  return extension == ".pw0";
}

bool PhotonNetworkUpload::has_enough_space_(uint32_t required_bytes,
                                             std::string &error) const {
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;
  const esp_err_t result = esp_vfs_fat_info(
      this->sd_card_->get_mount_path().c_str(), &total_bytes, &free_bytes);

  if (result != ESP_OK) {
    error = std::string("Lettura spazio libero: ") + esp_err_to_name(result);
    return false;
  }

  const uint64_t needed =
      static_cast<uint64_t>(required_bytes) + SPACE_RESERVE_BYTES;

  if (free_bytes < needed) {
    error = "Spazio insufficiente sulla microSD";
    return false;
  }

  return true;
}

bool PhotonNetworkUpload::install_uploaded_file_(
    const std::string &temporary_path,
    const std::string &final_path,
    std::string &error) const {
  const std::string backup_path = final_path + ".photon_bak";

  struct stat existing {};
  bool final_exists = stat(final_path.c_str(), &existing) == 0;

  // Recover an interrupted replacement from a previous power loss. The
  // backup name is tied to the destination file so its original name is
  // always known.
  struct stat backup_info {};
  const bool backup_exists = stat(backup_path.c_str(), &backup_info) == 0;
  if (!final_exists && backup_exists) {
    if (rename(backup_path.c_str(), final_path.c_str()) != 0) {
      error = std::string("Ripristino backup precedente: ") +
              std::strerror(errno);
      return false;
    }
    final_exists = true;
  } else if (final_exists && backup_exists) {
    unlink(backup_path.c_str());
  }

  if (final_exists && !this->overwrite_existing_) {
    error = "Il file esiste già";
    return false;
  }

  if (!final_exists) {
    if (rename(temporary_path.c_str(), final_path.c_str()) != 0) {
      error = std::string("Rinomina file: ") + std::strerror(errno);
      return false;
    }
    return true;
  }

  if (rename(final_path.c_str(), backup_path.c_str()) != 0) {
    error = std::string("Backup file esistente: ") + std::strerror(errno);
    return false;
  }

  if (rename(temporary_path.c_str(), final_path.c_str()) != 0) {
    const int install_errno = errno;
    rename(backup_path.c_str(), final_path.c_str());
    error = std::string("Installazione nuovo file: ") +
            std::strerror(install_errno);
    return false;
  }

  unlink(backup_path.c_str());
  return true;
}

esp_err_t PhotonNetworkUpload::handle_upload_(httpd_req_t *request) {
  if (!this->authorize_(request)) {
    httpd_resp_set_status(request, "401 Unauthorized");
    httpd_resp_set_hdr(request, "Connection", "close");
    httpd_resp_sendstr(request, "Token di caricamento non valido");
    return ESP_OK;
  }

  if (this->upload_active_.exchange(true)) {
    httpd_resp_set_status(request, "409 Conflict");
    httpd_resp_sendstr(request, "Un altro caricamento è già in corso");
    return ESP_OK;
  }

  const uint32_t started_at = millis();
  this->received_bytes_.store(0);
  this->expected_bytes_.store(request->content_len);
  this->clear_last_error_();
  this->set_status_("CONTROLLO MICROSD");

  std::string filename;
  std::string error;
  std::string temporary_path;

  auto fail = [&](const std::string &message, const char *http_status) {
    this->last_duration_ms_.store(millis() - started_at);
    this->finish_with_error_(message, temporary_path);
    httpd_resp_set_status(request, http_status);
    httpd_resp_set_hdr(request, "Connection", "close");
    httpd_resp_sendstr(request, message.c_str());
  };

  if (!this->extract_filename_(request, filename, error)) {
    fail(error, "400 Bad Request");
    return ESP_OK;
  }

  this->set_last_filename_(filename);

  if (request->content_len == 0) {
    fail("Il file è vuoto", "400 Bad Request");
    return ESP_OK;
  }

  if (request->content_len > this->max_upload_size_) {
    fail("Il file supera la dimensione massima configurata",
         "413 Payload Too Large");
    return ESP_OK;
  }

  if (!this->sd_card_->try_lock()) {
    fail("MicroSD occupata da un'altra operazione", "409 Conflict");
    return ESP_OK;
  }

  bool sd_locked = true;
  auto unlock_sd = [&]() {
    if (sd_locked) {
      this->sd_card_->unlock();
      sd_locked = false;
    }
  };

  if (!this->usb_msc_->is_app_mode() || !this->sd_card_->is_mounted()) {
    unlock_sd();
    fail("Restituire prima la microSD a ESPHome", "409 Conflict");
    return ESP_OK;
  }

  if (!this->has_enough_space_(request->content_len, error)) {
    unlock_sd();
    fail(error, "507 Insufficient Storage");
    return ESP_OK;
  }

  const std::string final_path =
      this->sd_card_->get_mount_path() + "/" + filename;
  temporary_path =
      this->sd_card_->get_mount_path() + "/.photon_upload.tmp";
  unlink(temporary_path.c_str());

  FILE *output = fopen(temporary_path.c_str(), "wb");
  if (output == nullptr) {
    unlock_sd();
    fail(std::string("Creazione file temporaneo: ") + std::strerror(errno),
         "500 Internal Server Error");
    return ESP_OK;
  }

  std::unique_ptr<uint8_t[]> buffer(
      new (std::nothrow) uint8_t[this->buffer_size_]);
  if (!buffer) {
    fclose(output);
    unlink(temporary_path.c_str());
    unlock_sd();
    fail("Memoria RAM insufficiente per il buffer",
         "500 Internal Server Error");
    return ESP_OK;
  }

  this->set_status_("CARICAMENTO IN CORSO");
  uint32_t remaining = request->content_len;
  uint8_t timeout_count = 0;

  while (remaining > 0) {
    const size_t wanted = std::min(
        static_cast<size_t>(remaining),
        static_cast<size_t>(this->buffer_size_));
    const int received = httpd_req_recv(
        request, reinterpret_cast<char *>(buffer.get()), wanted);

    if (received == HTTPD_SOCK_ERR_TIMEOUT) {
      if (++timeout_count <= 5) continue;
      error = "Timeout durante la ricezione";
      break;
    }

    if (received <= 0) {
      error = "Connessione interrotta durante la ricezione";
      break;
    }

    timeout_count = 0;
    const size_t written =
        fwrite(buffer.get(), 1, static_cast<size_t>(received), output);
    if (written != static_cast<size_t>(received)) {
      error = std::string("Scrittura microSD: ") + std::strerror(errno);
      break;
    }

    remaining -= static_cast<uint32_t>(received);
    this->received_bytes_.fetch_add(static_cast<uint32_t>(received));
  }

  bool file_ok = error.empty() && remaining == 0;
  if (file_ok && fflush(output) != 0) {
    error = std::string("Sincronizzazione file: ") + std::strerror(errno);
    file_ok = false;
  }

  if (file_ok && fsync(fileno(output)) != 0) {
    error = std::string("Flush microSD: ") + std::strerror(errno);
    file_ok = false;
  }

  if (fclose(output) != 0 && file_ok) {
    error = std::string("Chiusura file: ") + std::strerror(errno);
    file_ok = false;
  }

  if (file_ok) {
    this->set_status_("INSTALLAZIONE FILE");
    file_ok = this->install_uploaded_file_(
        temporary_path, final_path, error);
  }

  if (!file_ok) {
    unlink(temporary_path.c_str());
    unlock_sd();
    fail(error.empty() ? "Caricamento non completato" : error,
         "500 Internal Server Error");
    return ESP_OK;
  }

  temporary_path.clear();
  unlock_sd();

  this->last_duration_ms_.store(millis() - started_at);
  this->success_count_.fetch_add(1);
  this->upload_active_.store(false);
  this->clear_last_error_();
  this->set_status_("CARICAMENTO COMPLETATO");
  this->refresh_pending_.store(true);

  ESP_LOGI(TAG, "Uploaded %s (%" PRIu32 " bytes) in %" PRIu32 " ms",
           filename.c_str(), request->content_len,
           this->last_duration_ms_.load());

  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  httpd_resp_sendstr(request, "File caricato correttamente sulla microSD");
  return ESP_OK;
}

std::string PhotonNetworkUpload::percent_decode_(const char *value) {
  std::string result;
  if (value == nullptr) return result;

  for (size_t index = 0; value[index] != '\0'; index++) {
    if (value[index] == '%' && value[index + 1] != '\0' &&
        value[index + 2] != '\0' &&
        std::isxdigit(static_cast<unsigned char>(value[index + 1])) &&
        std::isxdigit(static_cast<unsigned char>(value[index + 2]))) {
      char hex[3]{value[index + 1], value[index + 2], '\0'};
      result.push_back(static_cast<char>(strtol(hex, nullptr, 16)));
      index += 2;
    } else if (value[index] == '+') {
      result.push_back(' ');
    } else {
      result.push_back(value[index]);
    }
  }

  return result;
}

std::string PhotonNetworkUpload::json_escape_(const std::string &value) {
  std::string result;
  result.reserve(value.size() + 8);
  for (unsigned char character : value) {
    switch (character) {
      case '\\': result += "\\\\"; break;
      case '"': result += "\\\""; break;
      case '\n': result += "\\n"; break;
      case '\r': result += "\\r"; break;
      case '\t': result += "\\t"; break;
      default:
        if (character >= 0x20) result.push_back(static_cast<char>(character));
        break;
    }
  }
  return result;
}

void PhotonNetworkUpload::set_status_(const std::string &status) {
  if (this->state_mutex_ == nullptr) {
    this->status_ = status;
    return;
  }
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  this->status_ = status;
  xSemaphoreGive(this->state_mutex_);
}

void PhotonNetworkUpload::set_last_filename_(const std::string &filename) {
  if (this->state_mutex_ == nullptr) {
    this->last_filename_ = filename;
    return;
  }
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  this->last_filename_ = filename;
  xSemaphoreGive(this->state_mutex_);
}

void PhotonNetworkUpload::set_last_error_(const std::string &error) {
  if (this->state_mutex_ == nullptr) {
    this->last_error_ = error;
    return;
  }
  xSemaphoreTake(this->state_mutex_, portMAX_DELAY);
  this->last_error_ = error;
  xSemaphoreGive(this->state_mutex_);
}

void PhotonNetworkUpload::clear_last_error_() {
  this->set_last_error_("");
}

void PhotonNetworkUpload::finish_with_error_(
    const std::string &error,
    const std::string &temporary_path) {
  if (!temporary_path.empty()) unlink(temporary_path.c_str());
  this->error_count_.fetch_add(1);
  this->upload_active_.store(false);
  this->set_last_error_(error);
  this->set_status_("ERRORE CARICAMENTO");
  ESP_LOGE(TAG, "%s", error.c_str());
}

}  // namespace photon_network_upload
}  // namespace esphome
