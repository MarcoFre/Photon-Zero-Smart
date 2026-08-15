#include "photon_pw0_analyzer.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <inttypes.h>
#include <limits>
#include <sys/stat.h>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace photon_pw0_analyzer {

static const char *const TAG = "photon_pw0_analyzer";
static const char *const COMPONENT_VERSION = "0.1.4-stat-size-fix";
static constexpr uint32_t HEADER_SCAN_BYTES = 128U * 1024U;
static constexpr uint32_t LAYER_RECORD_SIZE = 32U;
static constexpr uint32_t MAX_LAYER_COUNT = 20000U;
static constexpr uint32_t MAX_COMPRESSED_LAYER_BYTES = 2U * 1024U * 1024U;

void PhotonPW0Analyzer::setup() {
  ESP_LOGI(TAG, "Starting Photon PW0 Analyzer v%s", COMPONENT_VERSION);
  if (this->sd_card_ == nullptr) {
    this->fail_("Componente microSD non configurato");
    this->mark_failed();
    return;
  }
  if (this->auto_analyze_) {
    this->analyze_requested_ = true;
    this->state_ = AnalyzerState::WAITING_FOR_SD;
    this->status_ = "ATTESA MICROSD";
  }
}

void PhotonPW0Analyzer::loop() {
  if (this->is_failed()) return;

  if (!this->is_analyzing() && this->rescan_interval_ms_ > 0 &&
      static_cast<uint32_t>(millis() - this->last_rescan_ms_) >= this->rescan_interval_ms_) {
    this->last_rescan_ms_ = millis();
    if (this->auto_analyze_ && this->check_for_changed_file_()) {
      this->analyze_requested_ = true;
    }
  }

  if (this->analyze_requested_ && !this->is_analyzing()) {
    if (!this->sd_card_->is_mounted()) {
      this->state_ = AnalyzerState::WAITING_FOR_SD;
      this->status_ = "ATTESA MICROSD LOCALE";
      return;
    }
    this->analyze_requested_ = false;
    if (!this->begin_analysis_()) return;
  }

  if (this->state_ == AnalyzerState::OPENING) {
    if (!this->open_and_parse_()) return;
    this->state_ = AnalyzerState::READING_LAYERS;
    this->status_ = "RICOSTRUZIONE PROFILO";
  }

  if (this->state_ == AnalyzerState::READING_LAYERS) {
    const uint32_t started = millis();
    do {
      if (!this->process_one_layer_()) return;
      if (this->current_layer_index_ >= this->layer_count_) {
        this->state_ = AnalyzerState::FINALIZING;
        break;
      }
    } while (static_cast<uint32_t>(millis() - started) < this->loop_budget_ms_);
  }

  if (this->state_ == AnalyzerState::FINALIZING) {
    this->finalize_profile_();
    this->finish_analysis_();
  }
}

void PhotonPW0Analyzer::dump_config() {
  ESP_LOGCONFIG(TAG, "Photon PW0 Analyzer:");
  ESP_LOGCONFIG(TAG, "  Component version: %s", COMPONENT_VERSION);
  ESP_LOGCONFIG(TAG, "  Auto analyze: %s", YESNO(this->auto_analyze_));
  ESP_LOGCONFIG(TAG, "  Configured file: %s",
                this->configured_file_name_.empty() ? "newest .pw0" : this->configured_file_name_.c_str());
  ESP_LOGCONFIG(TAG, "  Profile: %ux%u", static_cast<unsigned>(this->profile_width_),
                static_cast<unsigned>(this->profile_height_));
  ESP_LOGCONFIG(TAG, "  Projection mode: %s",
                this->projection_mode_ == ProjectionMode::X ? "X" :
                this->projection_mode_ == ProjectionMode::Y ? "Y" : "AUTO");
  ESP_LOGCONFIG(TAG, "  Machine overhead: %.3f s/layer", this->machine_overhead_s_);
  ESP_LOGCONFIG(TAG, "  Loop budget: %" PRIu32 " ms", this->loop_budget_ms_);
  ESP_LOGCONFIG(TAG, "  Status: %s", this->status_.c_str());
  if (this->is_ready()) {
    ESP_LOGCONFIG(TAG, "  File: %s", this->active_file_name_.c_str());
    ESP_LOGCONFIG(TAG, "  Resolution: %" PRIu32 "x%" PRIu32,
                  this->resolution_x_, this->resolution_y_);
    ESP_LOGCONFIG(TAG, "  Layers: %" PRIu32, this->layer_count_);
    ESP_LOGCONFIG(TAG, "  Height: %.2f mm", this->total_height_mm_);
    ESP_LOGCONFIG(TAG, "  Projection selected: %s", this->selected_projection_name_.c_str());
    ESP_LOGCONFIG(TAG, "  Estimated print time: %.1f s", this->estimated_print_seconds_);
  }
  if (!this->last_error_.empty()) {
    ESP_LOGCONFIG(TAG, "  Last error: %s", this->last_error_.c_str());
  }
}

void PhotonPW0Analyzer::request_analyze() {
  this->requested_file_name_.clear();
  this->force_reanalyze_ = true;
  this->analyze_requested_ = true;
  if (!this->is_analyzing()) {
    this->status_ = "ANALISI RICHIESTA";
  }
}

void PhotonPW0Analyzer::request_analyze_file(const std::string &file_name) {
  this->requested_file_name_ = file_name;
  this->force_reanalyze_ = true;
  this->analyze_requested_ = true;
  if (!this->is_analyzing()) {
    this->status_ = "ANALISI FILE RICHIESTA";
  }
}

void PhotonPW0Analyzer::clear_result() {
  if (this->is_analyzing()) return;
  this->active_file_name_.clear();
  this->active_file_path_.clear();
  this->active_file_size_ = 0;
  this->active_file_mtime_ = 0;
  this->profile_bitmap_.clear();
  this->profile_generation_++;
  this->state_ = AnalyzerState::IDLE;
  this->status_ = "IN ATTESA";
  this->last_error_.clear();
}

float PhotonPW0Analyzer::get_progress_percent() const {
  if (this->state_ == AnalyzerState::READY) return 100.0f;
  if (this->state_ == AnalyzerState::OPENING) return 1.0f;
  if (this->state_ == AnalyzerState::FINALIZING) return 99.0f;
  if (this->state_ != AnalyzerState::READING_LAYERS || this->layer_count_ == 0) return 0.0f;
  return std::min(99.0f, 100.0f * static_cast<float>(this->current_layer_index_) /
                              static_cast<float>(this->layer_count_));
}

float PhotonPW0Analyzer::get_layer_cycle_seconds(
    uint32_t zero_based_layer) const {
  if (zero_based_layer >= this->layer_count_ ||
      this->cumulative_layer_seconds_.size() != this->layer_count_ + 1U) {
    return 0.0f;
  }
  return this->cumulative_layer_seconds_[zero_based_layer + 1U] -
         this->cumulative_layer_seconds_[zero_based_layer];
}

float PhotonPW0Analyzer::get_nominal_seconds_before_layer(
    uint32_t one_based_layer) const {
  if (this->cumulative_layer_seconds_.empty() || one_based_layer <= 1U) {
    return 0.0f;
  }
  const uint32_t completed = std::min<uint32_t>(
      this->layer_count_, one_based_layer - 1U);
  return this->cumulative_layer_seconds_[completed];
}

float PhotonPW0Analyzer::get_nominal_remaining_seconds_from_layer(
    uint32_t one_based_layer) const {
  if (this->cumulative_layer_seconds_.size() != this->layer_count_ + 1U) {
    return this->estimated_print_seconds_;
  }
  if (one_based_layer == 0U) {
    return this->estimated_print_seconds_;
  }
  const uint32_t completed = std::min<uint32_t>(
      this->layer_count_, one_based_layer - 1U);
  return std::max(0.0f,
                  this->estimated_print_seconds_ -
                      this->cumulative_layer_seconds_[completed]);
}

int32_t PhotonPW0Analyzer::find_layer_overlapping_range(
    uint32_t file_offset, uint32_t length,
    uint32_t *overlap_bytes) const {
  if (overlap_bytes != nullptr) {
    *overlap_bytes = 0U;
  }
  if (length == 0U || this->layer_records_.empty()) {
    return -1;
  }

  const uint64_t range_start = file_offset;
  const uint64_t range_end = range_start + length;

  auto first = std::lower_bound(
      this->layer_records_.begin(), this->layer_records_.end(), range_start,
      [](const PW0LayerRecord &record, uint64_t value) {
        return static_cast<uint64_t>(record.data_offset) + record.data_size <= value;
      });

  uint32_t best_overlap = 0U;
  int32_t best_index = -1;
  for (auto it = first; it != this->layer_records_.end(); ++it) {
    const uint64_t layer_start = it->data_offset;
    if (layer_start >= range_end) {
      break;
    }
    const uint64_t layer_end = layer_start + it->data_size;
    const uint64_t overlap_start = std::max(range_start, layer_start);
    const uint64_t overlap_end = std::min(range_end, layer_end);
    if (overlap_start < overlap_end) {
      const uint32_t overlap = static_cast<uint32_t>(overlap_end - overlap_start);
      if (overlap > best_overlap) {
        best_overlap = overlap;
        best_index = static_cast<int32_t>(
            std::distance(this->layer_records_.begin(), it));
      }
    }
  }

  if (overlap_bytes != nullptr) {
    *overlap_bytes = best_overlap;
  }
  return best_index;
}

uint32_t PhotonPW0Analyzer::get_layer_data_offset(
    uint32_t zero_based_layer) const {
  return zero_based_layer < this->layer_records_.size()
             ? this->layer_records_[zero_based_layer].data_offset
             : 0U;
}

uint32_t PhotonPW0Analyzer::get_layer_data_size(
    uint32_t zero_based_layer) const {
  return zero_based_layer < this->layer_records_.size()
             ? this->layer_records_[zero_based_layer].data_size
             : 0U;
}

bool PhotonPW0Analyzer::get_profile_pixel(uint16_t x, uint16_t y) const {
  return this->bitmap_get_(this->profile_bitmap_, x, y);
}

uint16_t PhotonPW0Analyzer::get_profile_row_first(uint16_t y) const {
  if (y >= this->profile_height_) return this->profile_width_;
  for (uint16_t x = 0; x < this->profile_width_; x++) {
    if (this->get_profile_pixel(x, y)) return x;
  }
  return this->profile_width_;
}

uint16_t PhotonPW0Analyzer::get_profile_row_last(uint16_t y) const {
  if (y >= this->profile_height_) return this->profile_width_;
  for (int x = static_cast<int>(this->profile_width_) - 1; x >= 0; x--) {
    if (this->get_profile_pixel(static_cast<uint16_t>(x), y)) return static_cast<uint16_t>(x);
  }
  return this->profile_width_;
}

bool PhotonPW0Analyzer::begin_analysis_() {
  std::string path;
  std::string name;
  uint32_t size = 0;
  uint32_t mtime = 0;

  if (!this->sd_card_->try_lock()) {
    this->analyze_requested_ = true;
    this->state_ = AnalyzerState::WAITING_FOR_SD;
    this->status_ = "MICROSD OCCUPATA";
    return false;
  }
  this->sd_locked_ = true;

  if (!this->find_candidate_file_(path, name, size, mtime)) {
    this->fail_("Nessun file .pw0 disponibile");
    return false;
  }

  if (!this->force_reanalyze_ && this->is_ready() &&
      path == this->active_file_path_ && size == this->active_file_size_ &&
      mtime == this->active_file_mtime_) {
    this->close_file_and_unlock_();
    return false;
  }

  this->force_reanalyze_ = false;
  this->active_file_path_ = path;
  this->active_file_name_ = name;
  this->active_file_size_ = size;
  this->active_file_mtime_ = mtime;
  this->last_error_.clear();
  this->reset_work_buffers_();
  this->state_ = AnalyzerState::OPENING;
  this->status_ = "APERTURA FILE PW0";
  ESP_LOGI(TAG, "Analyzing %s (%" PRIu32 " bytes)", name.c_str(), size);
  return true;
}

bool PhotonPW0Analyzer::find_candidate_file_(std::string &path, std::string &name,
                                              uint32_t &size, uint32_t &mtime) const {
  const std::string mount = this->sd_card_->get_mount_path();
  std::string wanted = !this->requested_file_name_.empty()
                           ? this->requested_file_name_
                           : this->configured_file_name_;
  if (!wanted.empty()) {
    path = wanted[0] == '/' ? wanted : mount + "/" + wanted;
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return false;
    const size_t slash = path.find_last_of('/');
    name = slash == std::string::npos ? path : path.substr(slash + 1);
    if (!has_pw0_extension_(name)) return false;
    if (info.st_size < 0) return false;
    const uint64_t file_size_u64 = static_cast<uint64_t>(info.st_size);
    size = static_cast<uint32_t>(std::min<uint64_t>(
        file_size_u64,
        static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())));
    mtime = static_cast<uint32_t>(info.st_mtime);
    return true;
  }

  DIR *dir = opendir(mount.c_str());
  if (dir == nullptr) return false;

  bool found = false;
  uint32_t best_mtime = 0;
  uint32_t best_size = 0;
  std::string best_name;
  std::string best_path;

  while (dirent *entry = readdir(dir)) {
    const std::string candidate_name = entry->d_name;
    if (!has_pw0_extension_(candidate_name)) continue;
    const std::string candidate_path = mount + "/" + candidate_name;
    struct stat info{};
    if (stat(candidate_path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) continue;
    if (info.st_size < 0) continue;
    const uint32_t candidate_mtime = static_cast<uint32_t>(info.st_mtime);
    const uint64_t candidate_size_u64 = static_cast<uint64_t>(info.st_size);
    const uint32_t candidate_size = static_cast<uint32_t>(
        std::min<uint64_t>(
            candidate_size_u64,
            static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())));
    if (!found || candidate_mtime > best_mtime ||
        (candidate_mtime == best_mtime && candidate_size > best_size)) {
      found = true;
      best_mtime = candidate_mtime;
      best_size = candidate_size;
      best_name = candidate_name;
      best_path = candidate_path;
    }
  }
  closedir(dir);
  if (!found) return false;
  path = best_path;
  name = best_name;
  size = best_size;
  mtime = best_mtime;
  return true;
}

bool PhotonPW0Analyzer::open_and_parse_() {
  this->file_ = fopen(this->active_file_path_.c_str(), "rb");
  if (this->file_ == nullptr) {
    this->fail_(std::string("Apertura PW0: ") + strerror(errno));
    return false;
  }
  return this->parse_header_and_layers_(this->file_);
}

bool PhotonPW0Analyzer::parse_header_and_layers_(FILE *file) {
  if (fseek(file, 0, SEEK_END) != 0) {
    this->fail_("Impossibile misurare il file PW0");
    return false;
  }
  const long file_size_long = ftell(file);
  if (file_size_long < 0) {
    this->fail_("Dimensione PW0 non valida");
    return false;
  }
  const uint32_t file_size = static_cast<uint32_t>(file_size_long);

  // Read only the fixed signature bytes here. The previous implementation
  // allocated a 128 KiB std::vector during boot; on a graphics-heavy ESPHome
  // build that could fail before PSRAM was used and trigger cxa_allocate_exception.
  std::array<uint8_t, 16> signature{};
  if (fseek(file, 0, SEEK_SET) != 0 ||
      fread(signature.data(), 1, signature.size(), file) != signature.size()) {
    this->fail_("Lettura firma PW0 incompleta");
    return false;
  }
  if (memcmp(signature.data(), "ANYCUBIC", 8) != 0) {
    this->fail_("Firma ANYCUBIC non trovata");
    return false;
  }

  const uint32_t scan_limit = std::min(file_size, HEADER_SCAN_BYTES);
  uint32_t header_tag = 0;
  uint32_t layer_tag = 0;
  if (!find_tag_in_file_(file, "HEADER", scan_limit, header_tag) ||
      !find_tag_in_file_(file, "LAYERDEF", scan_limit, layer_tag)) {
    this->fail_("Sezioni HEADER/LAYERDEF non trovate");
    return false;
  }

  if (static_cast<uint64_t>(header_tag) + 68U > file_size ||
      static_cast<uint64_t>(layer_tag) + 20U > file_size) {
    this->fail_("Intestazione PW0 troncata");
    return false;
  }

  std::array<uint8_t, 68> header_block{};
  std::array<uint8_t, 20> layer_block{};
  if (fseek(file, static_cast<long>(header_tag), SEEK_SET) != 0 ||
      fread(header_block.data(), 1, header_block.size(), file) != header_block.size() ||
      fseek(file, static_cast<long>(layer_tag), SEEK_SET) != 0 ||
      fread(layer_block.data(), 1, layer_block.size(), file) != layer_block.size()) {
    this->fail_("Lettura metadati PW0 incompleta");
    return false;
  }

  this->layer_height_mm_ = read_f32_le_(&header_block[20]);
  this->normal_exposure_s_ = read_f32_le_(&header_block[24]);
  this->off_time_s_ = read_f32_le_(&header_block[28]);
  this->bottom_exposure_s_ = read_f32_le_(&header_block[32]);
  this->bottom_layer_count_ = static_cast<uint32_t>(
      std::max(0.0f, read_f32_le_(&header_block[36])) + 0.5f);
  this->lift_distance_mm_ = read_f32_le_(&header_block[40]);
  this->lift_speed_mm_s_ = read_f32_le_(&header_block[44]);
  this->retract_speed_mm_s_ = read_f32_le_(&header_block[48]);
  this->resolution_x_ = read_u32_le_(&header_block[60]);
  this->resolution_y_ = read_u32_le_(&header_block[64]);
  this->layer_count_ = read_u32_le_(&layer_block[16]);

  if (this->resolution_x_ == 0 || this->resolution_y_ == 0 ||
      this->resolution_x_ > 20000 || this->resolution_y_ > 20000) {
    this->fail_("Risoluzione PW0 non valida");
    return false;
  }
  if (this->layer_count_ == 0 || this->layer_count_ > MAX_LAYER_COUNT) {
    this->fail_("Numero layer PW0 non valido");
    return false;
  }
  if (!(this->layer_height_mm_ > 0.0f && this->layer_height_mm_ < 10.0f)) {
    this->fail_("Altezza layer PW0 non valida");
    return false;
  }

  const uint32_t table_offset = layer_tag + 20U;
  const uint64_t table_end = static_cast<uint64_t>(table_offset) +
                             static_cast<uint64_t>(this->layer_count_) * LAYER_RECORD_SIZE;
  if (table_end > file_size) {
    this->fail_("Tabella layer oltre la fine del file");
    return false;
  }

  // Parse one 32-byte record at a time instead of allocating a second large
  // temporary table buffer. Only the final record vector remains resident.
  this->layer_records_.clear();
  this->layer_records_.resize(this->layer_count_);
  if (fseek(file, static_cast<long>(table_offset), SEEK_SET) != 0) {
    this->fail_("Seek tabella layer fallito");
    return false;
  }

  this->estimated_print_seconds_ = 0.0f;
  this->cumulative_layer_seconds_.assign(this->layer_count_ + 1U, 0.0f);
  uint32_t max_compressed_size = 0;
  std::array<uint8_t, LAYER_RECORD_SIZE> record_bytes{};
  for (uint32_t i = 0; i < this->layer_count_; i++) {
    if (fread(record_bytes.data(), 1, record_bytes.size(), file) != record_bytes.size()) {
      this->fail_("Lettura tabella layer incompleta");
      return false;
    }

    const uint8_t *ptr = record_bytes.data();
    auto &record = this->layer_records_[i];
    record.data_offset = read_u32_le_(ptr + 0);
    record.data_size = read_u32_le_(ptr + 4);
    record.lift_distance_mm = read_f32_le_(ptr + 8);
    record.lift_speed_mm_s = read_f32_le_(ptr + 12);
    record.exposure_s = read_f32_le_(ptr + 16);
    record.layer_height_mm = read_f32_le_(ptr + 20);
    record.white_pixels = read_u32_le_(ptr + 24);
    record.reserved = read_u32_le_(ptr + 28);

    if (record.data_size == 0 || record.data_size > MAX_COMPRESSED_LAYER_BYTES ||
        static_cast<uint64_t>(record.data_offset) + record.data_size > file_size) {
      this->fail_("Dati compressi di un layer non validi");
      return false;
    }
    max_compressed_size = std::max(max_compressed_size, record.data_size);

    const float lift_distance = record.lift_distance_mm > 0.0f
                                    ? record.lift_distance_mm : this->lift_distance_mm_;
    const float lift_speed = record.lift_speed_mm_s > 0.0f
                                 ? record.lift_speed_mm_s : this->lift_speed_mm_s_;
    const float retract_speed = this->retract_speed_mm_s_ > 0.0f
                                    ? this->retract_speed_mm_s_ : lift_speed;
    const float exposure = record.exposure_s > 0.0f
                               ? record.exposure_s
                               : (i < this->bottom_layer_count_ ? this->bottom_exposure_s_
                                                                : this->normal_exposure_s_);
    float layer_cycle = exposure + this->off_time_s_ + this->machine_overhead_s_;
    if (lift_distance > 0.0f && lift_speed > 0.0f) {
      layer_cycle += lift_distance / lift_speed;
    }
    if (lift_distance > 0.0f && retract_speed > 0.0f) {
      layer_cycle += lift_distance / retract_speed;
    }
    this->estimated_print_seconds_ += layer_cycle;
    this->cumulative_layer_seconds_[i + 1U] = this->estimated_print_seconds_;
  }

  this->total_height_mm_ = this->layer_count_ * this->layer_height_mm_;
  this->compressed_layer_.resize(max_compressed_size);
  this->projection_x_occupancy_.assign(this->profile_width_, 0);
  this->projection_y_occupancy_.assign(this->profile_width_, 0);
  const size_t bitmap_size = static_cast<size_t>(this->profile_height_) * this->bitmap_row_bytes_();
  this->raw_profile_x_.assign(bitmap_size, 0);
  this->raw_profile_y_.assign(bitmap_size, 0);
  this->profile_bitmap_.assign(bitmap_size, 0);
  this->current_layer_index_ = 0;

  ESP_LOGI(TAG, "PW0 parsed: %" PRIu32 " layers, %" PRIu32 "x%" PRIu32
                ", %.3f mm, profile %ux%u",
           this->layer_count_, this->resolution_x_, this->resolution_y_,
           this->total_height_mm_, static_cast<unsigned>(this->profile_width_),
           static_cast<unsigned>(this->profile_height_));
  return true;
}

bool PhotonPW0Analyzer::process_one_layer_() {
  if (this->current_layer_index_ >= this->layer_count_) return true;
  const uint16_t row = static_cast<uint16_t>(std::min<uint32_t>(
      this->profile_height_ - 1U,
      static_cast<uint32_t>((static_cast<uint64_t>(this->current_layer_index_) *
                             this->profile_height_) / this->layer_count_)));
  if (!this->decode_layer_projection_(this->layer_records_[this->current_layer_index_], row)) {
    return false;
  }
  this->current_layer_index_++;
  if ((this->current_layer_index_ % 50U) == 0U || this->current_layer_index_ == this->layer_count_) {
    ESP_LOGD(TAG, "Profile reconstruction: %" PRIu32 "/%" PRIu32 " layers (%.1f%%)",
             this->current_layer_index_, this->layer_count_, this->get_progress_percent());
  }
  return true;
}

bool PhotonPW0Analyzer::decode_layer_projection_(const PW0LayerRecord &record,
                                                  uint16_t profile_row) {
  if (fseek(this->file_, record.data_offset, SEEK_SET) != 0) {
    this->fail_("Seek dati layer fallito");
    return false;
  }
  if (record.data_size > this->compressed_layer_.size()) {
    this->compressed_layer_.resize(record.data_size);
  }
  if (fread(this->compressed_layer_.data(), 1, record.data_size, this->file_) != record.data_size) {
    this->fail_("Lettura dati layer incompleta");
    return false;
  }

  std::fill(this->projection_x_occupancy_.begin(), this->projection_x_occupancy_.end(), 0);
  std::fill(this->projection_y_occupancy_.begin(), this->projection_y_occupancy_.end(), 0);

  const uint64_t total_pixels = static_cast<uint64_t>(this->resolution_x_) * this->resolution_y_;
  uint64_t pixel_position = 0;
  for (uint32_t index = 0; index + 1U < record.data_size && pixel_position < total_pixels; index += 2U) {
    const uint16_t word = static_cast<uint16_t>(
        (static_cast<uint16_t>(this->compressed_layer_[index]) << 8U) |
        this->compressed_layer_[index + 1U]);
    const uint32_t run = word & 0x0FFFU;
    if (run == 0) continue;
    const uint64_t run_end = std::min(total_pixels, pixel_position + run);
    if ((word & 0xF000U) != 0U) {
      uint64_t position = pixel_position;
      while (position < run_end) {
        const uint32_t source_y = static_cast<uint32_t>(position / this->resolution_x_);
        const uint64_t source_row_end = std::min<uint64_t>(
            run_end, (static_cast<uint64_t>(source_y) + 1U) * this->resolution_x_);
        const uint32_t source_x_first = static_cast<uint32_t>(position % this->resolution_x_);
        const uint32_t source_x_last = static_cast<uint32_t>((source_row_end - 1U) % this->resolution_x_);
        const uint16_t bin_x_first = static_cast<uint16_t>(
            std::min<uint32_t>(this->profile_width_ - 1U,
                               (static_cast<uint64_t>(source_x_first) * this->profile_width_) /
                                   this->resolution_x_));
        const uint16_t bin_x_last = static_cast<uint16_t>(
            std::min<uint32_t>(this->profile_width_ - 1U,
                               (static_cast<uint64_t>(source_x_last) * this->profile_width_) /
                                   this->resolution_x_));
        for (uint16_t x = bin_x_first; x <= bin_x_last; x++) {
          this->projection_x_occupancy_[x] = 1;
        }
        const uint16_t bin_y = static_cast<uint16_t>(
            std::min<uint32_t>(this->profile_width_ - 1U,
                               (static_cast<uint64_t>(source_y) * this->profile_width_) /
                                   this->resolution_y_));
        this->projection_y_occupancy_[bin_y] = 1;
        position = source_row_end;
      }
    }
    pixel_position = run_end;
  }

  if (pixel_position != total_pixels) {
    ESP_LOGW(TAG, "Layer %" PRIu32 " decoded to %" PRIu64 "/%" PRIu64 " pixels",
             this->current_layer_index_, pixel_position, total_pixels);
  }

  for (uint16_t x = 0; x < this->profile_width_; x++) {
    if (this->projection_x_occupancy_[x]) this->bitmap_set_(this->raw_profile_x_, x, profile_row);
    if (this->projection_y_occupancy_[x]) this->bitmap_set_(this->raw_profile_y_, x, profile_row);
  }
  return true;
}

void PhotonPW0Analyzer::finalize_profile_() {
  this->choose_projection_();
}

void PhotonPW0Analyzer::choose_projection_() {
  const std::vector<uint8_t> *selected = &this->raw_profile_x_;
  this->selected_projection_name_ = "X";
  if (this->projection_mode_ == ProjectionMode::Y) {
    selected = &this->raw_profile_y_;
    this->selected_projection_name_ = "Y";
  } else if (this->projection_mode_ == ProjectionMode::AUTO) {
    const float score_x = this->calculate_projection_score_(this->raw_profile_x_);
    const float score_y = this->calculate_projection_score_(this->raw_profile_y_);
    if (score_y > score_x) {
      selected = &this->raw_profile_y_;
      this->selected_projection_name_ = "Y AUTO";
    } else {
      this->selected_projection_name_ = "X AUTO";
    }
    ESP_LOGI(TAG, "Projection scores: X %.2f, Y %.2f -> %s",
             score_x, score_y, this->selected_projection_name_.c_str());
  }
  this->normalize_profile_(*selected);
}

float PhotonPW0Analyzer::calculate_projection_score_(const std::vector<uint8_t> &source) const {
  if (source.empty()) return 0.0f;
  float sum_width = 0.0f;
  float sum_width_sq = 0.0f;
  float sum_segments = 0.0f;
  uint32_t rows = 0;
  for (uint16_t y = 0; y < this->profile_height_; y++) {
    int first = -1;
    int last = -1;
    uint16_t segments = 0;
    bool inside = false;
    for (uint16_t x = 0; x < this->profile_width_; x++) {
      const bool value = this->bitmap_get_(source, x, y);
      if (value) {
        if (first < 0) first = x;
        last = x;
        if (!inside) segments++;
      }
      inside = value;
    }
    if (first >= 0) {
      const float width = static_cast<float>(last - first + 1);
      sum_width += width;
      sum_width_sq += width * width;
      sum_segments += segments;
      rows++;
    }
  }
  if (rows == 0) return 0.0f;
  const float mean_width = sum_width / rows;
  const float variance = std::max(0.0f, sum_width_sq / rows - mean_width * mean_width);
  const float mean_segments = sum_segments / rows;
  return variance + mean_segments * 5.0f;
}

void PhotonPW0Analyzer::normalize_profile_(const std::vector<uint8_t> &source) {
  this->bitmap_clear_(this->profile_bitmap_);
  int global_first = this->profile_width_;
  int global_last = -1;
  for (uint16_t y = 0; y < this->profile_height_; y++) {
    for (uint16_t x = 0; x < this->profile_width_; x++) {
      if (this->bitmap_get_(source, x, y)) {
        global_first = std::min(global_first, static_cast<int>(x));
        global_last = std::max(global_last, static_cast<int>(x));
      }
    }
  }
  if (global_last < global_first) return;

  const uint16_t margin = this->profile_width_ >= 64 ? 4U : 2U;
  const uint16_t available = std::max<uint16_t>(1U, this->profile_width_ - margin * 2U);
  const uint16_t span = static_cast<uint16_t>(global_last - global_first + 1);

  for (uint16_t y = 0; y < this->profile_height_; y++) {
    for (int x = global_first; x <= global_last; x++) {
      if (!this->bitmap_get_(source, static_cast<uint16_t>(x), y)) continue;
      const uint16_t relative = static_cast<uint16_t>(x - global_first);
      uint16_t first = static_cast<uint16_t>(
          margin + (static_cast<uint32_t>(relative) * available) / span);
      int last = static_cast<int>(margin) +
                 static_cast<int>((static_cast<uint32_t>(relative + 1U) * available) / span) - 1;
      if (last < first) last = first;
      first = std::min<uint16_t>(first, this->profile_width_ - 1U);
      last = std::min<int>(last, this->profile_width_ - 1U);
      for (uint16_t nx = first; nx <= static_cast<uint16_t>(last); nx++) {
        this->bitmap_set_(this->profile_bitmap_, nx, y);
      }
    }
  }
}

void PhotonPW0Analyzer::finish_analysis_() {
  this->close_file_and_unlock_();
  this->raw_profile_x_.clear();
  this->raw_profile_y_.clear();
  this->projection_x_occupancy_.clear();
  this->projection_y_occupancy_.clear();
  this->compressed_layer_.clear();
  this->layer_records_.clear();
  this->state_ = AnalyzerState::READY;
  this->status_ = "PROFILO PW0 PRONTO";
  this->last_error_.clear();
  this->profile_generation_++;
  ESP_LOGI(TAG, "PW0 profile ready: %s, %" PRIu32 " layers, %.2f mm, projection %s",
           this->active_file_name_.c_str(), this->layer_count_, this->total_height_mm_,
           this->selected_projection_name_.c_str());
}

void PhotonPW0Analyzer::fail_(const std::string &message) {
  this->close_file_and_unlock_();
  this->state_ = AnalyzerState::ERROR;
  this->status_ = "ERRORE ANALISI PW0";
  this->last_error_ = message;
  ESP_LOGE(TAG, "%s", message.c_str());
}

void PhotonPW0Analyzer::close_file_and_unlock_() {
  if (this->file_ != nullptr) {
    fclose(this->file_);
    this->file_ = nullptr;
  }
  if (this->sd_locked_ && this->sd_card_ != nullptr) {
    this->sd_card_->unlock();
    this->sd_locked_ = false;
  }
}

void PhotonPW0Analyzer::reset_work_buffers_() {
  this->close_file_and_unlock_();
  // begin_analysis_ owns the lock; restore it after the generic cleanup.
  if (this->sd_card_ != nullptr && this->sd_card_->try_lock()) {
    this->sd_locked_ = true;
  } else {
    this->sd_locked_ = false;
  }
  this->resolution_x_ = 0;
  this->resolution_y_ = 0;
  this->layer_count_ = 0;
  this->bottom_layer_count_ = 0;
  this->layer_height_mm_ = 0.0f;
  this->total_height_mm_ = 0.0f;
  this->normal_exposure_s_ = 0.0f;
  this->bottom_exposure_s_ = 0.0f;
  this->off_time_s_ = 0.0f;
  this->lift_distance_mm_ = 0.0f;
  this->lift_speed_mm_s_ = 0.0f;
  this->retract_speed_mm_s_ = 0.0f;
  this->estimated_print_seconds_ = 0.0f;
  this->current_layer_index_ = 0;
  this->layer_records_.clear();
  this->cumulative_layer_seconds_.clear();
  this->compressed_layer_.clear();
  this->projection_x_occupancy_.clear();
  this->projection_y_occupancy_.clear();
  this->raw_profile_x_.clear();
  this->raw_profile_y_.clear();
  this->selected_projection_name_ = "--";
}

bool PhotonPW0Analyzer::check_for_changed_file_() {
  if (!this->sd_card_->is_mounted() || this->sd_card_->is_busy()) return false;
  if (!this->sd_card_->try_lock()) return false;
  std::string path;
  std::string name;
  uint32_t size = 0;
  uint32_t mtime = 0;
  const bool found = this->find_candidate_file_(path, name, size, mtime);
  this->sd_card_->unlock();
  if (!found) return false;
  return !this->is_ready() || path != this->active_file_path_ ||
         size != this->active_file_size_ || mtime != this->active_file_mtime_;
}

bool PhotonPW0Analyzer::has_pw0_extension_(const std::string &name) {
  if (name.size() < 4) return false;
  const size_t offset = name.size() - 4;
  return name[offset] == '.' &&
         (name[offset + 1] == 'p' || name[offset + 1] == 'P') &&
         (name[offset + 2] == 'w' || name[offset + 2] == 'W') &&
         name[offset + 3] == '0';
}

uint32_t PhotonPW0Analyzer::read_u32_le_(const uint8_t *ptr) {
  return static_cast<uint32_t>(ptr[0]) |
         (static_cast<uint32_t>(ptr[1]) << 8U) |
         (static_cast<uint32_t>(ptr[2]) << 16U) |
         (static_cast<uint32_t>(ptr[3]) << 24U);
}

float PhotonPW0Analyzer::read_f32_le_(const uint8_t *ptr) {
  const uint32_t raw = read_u32_le_(ptr);
  float value = 0.0f;
  memcpy(&value, &raw, sizeof(value));
  return value;
}

bool PhotonPW0Analyzer::find_tag_in_file_(FILE *file, const char *tag,
                                                  uint32_t scan_limit,
                                                  uint32_t &offset) {
  const size_t tag_length = strlen(tag);
  if (file == nullptr || tag_length == 0 || tag_length > 31U || scan_limit < tag_length) {
    return false;
  }
  if (fseek(file, 0, SEEK_SET) != 0) return false;

  static constexpr size_t CHUNK_SIZE = 1024U;
  std::array<uint8_t, CHUNK_SIZE + 32U> buffer{};
  size_t carry = 0;
  uint32_t consumed = 0;

  while (consumed < scan_limit) {
    const size_t wanted = std::min<size_t>(CHUNK_SIZE, scan_limit - consumed);
    const size_t read = fread(buffer.data() + carry, 1, wanted, file);
    if (read == 0) break;

    const size_t available = carry + read;
    const auto begin = buffer.begin();
    const auto end = begin + static_cast<std::ptrdiff_t>(available);
    const auto found = std::search(begin, end, tag, tag + tag_length);
    if (found != end) {
      const size_t local = static_cast<size_t>(std::distance(begin, found));
      offset = consumed - static_cast<uint32_t>(carry) + static_cast<uint32_t>(local);
      return true;
    }

    carry = std::min(tag_length - 1U, available);
    if (carry > 0) {
      memmove(buffer.data(), buffer.data() + available - carry, carry);
    }
    consumed += static_cast<uint32_t>(read);
  }
  return false;
}

bool PhotonPW0Analyzer::bitmap_get_(const std::vector<uint8_t> &bitmap,
                                     uint16_t x, uint16_t y) const {
  if (x >= this->profile_width_ || y >= this->profile_height_) return false;
  const size_t index = static_cast<size_t>(y) * this->bitmap_row_bytes_() + x / 8U;
  if (index >= bitmap.size()) return false;
  return (bitmap[index] & static_cast<uint8_t>(1U << (x & 7U))) != 0;
}

void PhotonPW0Analyzer::bitmap_set_(std::vector<uint8_t> &bitmap,
                                     uint16_t x, uint16_t y) {
  if (x >= this->profile_width_ || y >= this->profile_height_) return;
  const size_t index = static_cast<size_t>(y) * this->bitmap_row_bytes_() + x / 8U;
  if (index >= bitmap.size()) return;
  bitmap[index] |= static_cast<uint8_t>(1U << (x & 7U));
}

void PhotonPW0Analyzer::bitmap_clear_(std::vector<uint8_t> &bitmap) {
  std::fill(bitmap.begin(), bitmap.end(), 0);
}

}  // namespace photon_pw0_analyzer
}  // namespace esphome
