#include "fx_uniforms.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>

namespace pupshade::fx {
namespace {

const reshadefx::annotation* find_annotation(const std::vector<reshadefx::annotation>& list,
                                             const std::string& name) {
  for (const reshadefx::annotation& a : list) {
    if (a.name == name) return &a;
  }
  return nullptr;
}

UiType parse_ui_type(const std::string& text, ValueKind kind) {
  if (text == "slider") return UiType::kSlider;
  if (text == "drag") return UiType::kDrag;
  if (text == "input") return UiType::kInput;
  if (text == "color") return UiType::kColor;
  if (text == "combo") return UiType::kCombo;
  if (text == "radio") return UiType::kRadio;
  if (text == "list") return UiType::kList;
  if (kind == ValueKind::kBool) return UiType::kCheckbox;
  return text.empty() ? UiType::kInput : UiType::kNone;
}

Source parse_source(const std::string& text) {
  if (text.empty()) return Source::kNone;
  if (text == "timer") return Source::kTimer;
  if (text == "frametime") return Source::kFrameTime;
  if (text == "framecount") return Source::kFrameCount;
  if (text == "random") return Source::kRandom;
  if (text == "pingpong") return Source::kPingPong;
  if (text == "date") return Source::kDate;
  if (text == "mousepoint") return Source::kMousePoint;
  if (text == "mousedelta") return Source::kMouseDelta;
  if (text == "mousebutton") return Source::kMouseButton;
  if (text == "mousewheel") return Source::kMouseWheel;
  if (text == "overlay_open" || text == "ui_open") return Source::kOverlayOpen;
  if (text == "overlay_active" || text == "ui_active") return Source::kOverlayActive;
  if (text == "key") return Source::kKey;
  if (text == "bufready_depth") return Source::kDepthReady;
  return Source::kUnsupported;
}

/// ui_items is one string with entries separated by NUL characters.
std::vector<std::string> split_items(const std::string& text) {
  std::vector<std::string> items;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\0', start);
    if (end == std::string::npos) end = text.size();
    items.push_back(text.substr(start, end - start));
    start = end + 1;
  }
  return items;
}

ValueKind kind_of(const reshadefx::type& type) {
  switch (type.base) {
    case reshadefx::type::t_bool:
      return ValueKind::kBool;
    case reshadefx::type::t_int:
    case reshadefx::type::t_min16int:
      return ValueKind::kInt;
    case reshadefx::type::t_uint:
    case reshadefx::type::t_min16uint:
      return ValueKind::kUint;
    default:
      return ValueKind::kFloat;
  }
}

float constant_component(const reshadefx::constant& value, ValueKind kind, uint32_t i) {
  switch (kind) {
    case ValueKind::kFloat:
      return value.as_float[i];
    case ValueKind::kInt:
      return static_cast<float>(value.as_int[i]);
    default:
      return static_cast<float>(value.as_uint[i]);
  }
}

}  // namespace

std::string annotation_string(const std::vector<reshadefx::annotation>& list, const std::string& name) {
  const reshadefx::annotation* a = find_annotation(list, name);
  return a != nullptr && (a->type.base == reshadefx::type::t_string) ? a->value.string_data : std::string();
}

float annotation_float(const std::vector<reshadefx::annotation>& list, const std::string& name,
                       float fallback, int component) {
  const reshadefx::annotation* a = find_annotation(list, name);
  if (a == nullptr || (a->type.base == reshadefx::type::t_string) || component < 0 || component >= 16)
    return fallback;
  if (a->type.is_floating_point()) return a->value.as_float[component];
  if (a->type.is_signed()) return static_cast<float>(a->value.as_int[component]);
  return static_cast<float>(a->value.as_uint[component]);
}

bool has_annotation(const std::vector<reshadefx::annotation>& list, const std::string& name) {
  return find_annotation(list, name) != nullptr;
}

Uniforms::Uniforms(const reshadefx::effect_module& module)
    : uniforms_(module.uniforms), data_((module.total_uniform_size + 15) & ~15u, 0) {
  infos_.reserve(uniforms_.size());
  for (const reshadefx::uniform& u : uniforms_) {
    const auto& notes = u.annotations;
    UniformInfo info;
    info.name = u.name;
    info.label = annotation_string(notes, "ui_label");
    if (info.label.empty()) info.label = u.name;
    info.tooltip = annotation_string(notes, "ui_tooltip");
    info.category = annotation_string(notes, "ui_category");
    info.units = annotation_string(notes, "ui_units");
    info.kind = kind_of(u.type);
    info.rows = std::max(1u, static_cast<uint32_t>(u.type.rows));
    info.cols = std::max(1u, static_cast<uint32_t>(u.type.cols));
    info.array_length = u.type.is_bounded_array() ? std::max(1u, u.type.array_length) : 1;
    info.ui = parse_ui_type(annotation_string(notes, "ui_type"), info.kind);
    info.ui_min = annotation_float(notes, "ui_min", 0.0f);
    info.ui_max = annotation_float(notes, "ui_max", info.kind == ValueKind::kFloat ? 1.0f : 100.0f);
    info.ui_step = annotation_float(notes, "ui_step", 0.0f);
    info.has_range = has_annotation(notes, "ui_min") || has_annotation(notes, "ui_max");
    info.items = split_items(annotation_string(notes, "ui_items"));
    info.source_name = annotation_string(notes, "source");
    info.source = parse_source(info.source_name);
    info.hidden =
        annotation_float(notes, "hidden", 0.0f) != 0.0f || annotation_float(notes, "noedit", 0.0f) != 0.0f;
    infos_.push_back(std::move(info));
  }
  ping_pong_direction_.assign(uniforms_.size(), 1.0f);
  for (size_t i = 0; i < uniforms_.size(); ++i) reset(i);
}

int Uniforms::find(const std::string& name) const {
  for (size_t i = 0; i < infos_.size(); ++i) {
    if (infos_[i].name == name) return static_cast<int>(i);
  }
  return -1;
}

size_t Uniforms::byte_offset(size_t index, uint32_t i) const {
  const UniformInfo& info = infos_[index];
  const uint32_t per_element = info.rows * info.cols;
  const uint32_t element = i / per_element;
  const uint32_t row = (i % per_element) / info.cols;
  const uint32_t col = i % info.cols;
  uint32_t word = 0;
  if (info.cols > 1) {
    word = element * info.rows * 4 + row * 4 + col;  // each matrix row is 16-byte aligned
  } else if (info.array_length > 1) {
    word = element * 4 + row;  // each array element is 16-byte aligned
  } else {
    word = row;
  }
  return uniforms_[index].offset + word * 4u;
}

void Uniforms::write(size_t index, uint32_t i, float value) {
  const size_t at = byte_offset(index, i);
  if (at + 4 > data_.size()) return;  // a malformed module; never write past the block
  uint32_t bits = 0;
  switch (infos_[index].kind) {
    case ValueKind::kFloat:
      std::memcpy(&bits, &value, 4);
      break;
    case ValueKind::kInt:
      bits = static_cast<uint32_t>(static_cast<int32_t>(std::lround(value)));
      break;
    case ValueKind::kUint:
      bits = static_cast<uint32_t>(std::max(0l, std::lround(value)));
      break;
    case ValueKind::kBool:
      bits = value != 0.0f ? 1u : 0u;
      break;
  }
  std::memcpy(data_.data() + at, &bits, 4);
}

float Uniforms::read(size_t index, uint32_t i) const {
  const size_t at = byte_offset(index, i);
  if (at + 4 > data_.size()) return 0.0f;
  uint32_t bits = 0;
  std::memcpy(&bits, data_.data() + at, 4);
  switch (infos_[index].kind) {
    case ValueKind::kFloat: {
      float value = 0.0f;
      std::memcpy(&value, &bits, 4);
      return value;
    }
    case ValueKind::kInt:
      return static_cast<float>(static_cast<int32_t>(bits));
    default:
      return static_cast<float>(bits);
  }
}

std::vector<float> Uniforms::get(size_t index) const {
  std::vector<float> values;
  if (index >= infos_.size()) return values;
  const uint32_t count = infos_[index].count();
  values.reserve(count);
  for (uint32_t i = 0; i < count; ++i) values.push_back(read(index, i));
  return values;
}

void Uniforms::set(size_t index, std::span<const float> values) {
  if (index >= infos_.size()) return;
  const uint32_t count = std::min<uint32_t>(infos_[index].count(), static_cast<uint32_t>(values.size()));
  for (uint32_t i = 0; i < count; ++i) {
    // NaN or infinity from a hand-edited settings file would poison the shader.
    if (std::isfinite(values[i])) write(index, i, values[i]);
  }
}

void Uniforms::reset(size_t index) {
  if (index >= infos_.size()) return;
  const reshadefx::uniform& u = uniforms_[index];
  const UniformInfo& info = infos_[index];
  const uint32_t per_element = info.rows * info.cols;
  for (uint32_t i = 0; i < info.count(); ++i) {
    float value = 0.0f;
    if (u.has_initializer_value && info.source == Source::kNone) {
      const uint32_t element = i / per_element;
      const reshadefx::constant& c = u.type.is_array() ? (element < u.initializer_value.array_data.size()
                                                              ? u.initializer_value.array_data[element]
                                                              : reshadefx::constant{})
                                                       : u.initializer_value;
      value = constant_component(c, info.kind, i % per_element);
    }
    write(index, i, value);
  }
}

bool Uniforms::is_default(size_t index) const {
  Uniforms copy(*this);
  copy.reset(index);
  return copy.get(index) == get(index);
}

void Uniforms::update_sources(const FrameInfo& frame) {
  for (size_t index = 0; index < infos_.size(); ++index) {
    const UniformInfo& info = infos_[index];
    const auto& notes = uniforms_[index].annotations;
    switch (info.source) {
      case Source::kNone:
      case Source::kUnsupported:
        break;
      case Source::kTimer: {
        // Wrap so float precision stays fine in long sessions, like ReShade's 32-bit ms timer.
        write(index, 0, static_cast<float>(std::fmod(frame.timer_ms, 16777216.0)));
        break;
      }
      case Source::kFrameTime:
        write(index, 0, frame.frame_time_ms);
        break;
      case Source::kFrameCount:
        if (info.kind == ValueKind::kBool) {
          write(index, 0, static_cast<float>(frame.frame_count % 2));
        } else {
          // Store the exact integer: a float round trip loses precision after 2^24 frames.
          const size_t at = byte_offset(index, 0);
          if (at + 4 <= data_.size()) std::memcpy(data_.data() + at, &frame.frame_count, 4);
        }
        break;
      case Source::kRandom: {
        const int lo = static_cast<int>(annotation_float(notes, "min", 0.0f));
        const int hi = static_cast<int>(annotation_float(notes, "max", 32767.0f));
        std::uniform_int_distribution<int> dist(std::min(lo, hi), std::max(lo, hi));
        for (uint32_t i = 0; i < info.count(); ++i) write(index, i, static_cast<float>(dist(random_)));
        break;
      }
      case Source::kPingPong: {
        const float lo = annotation_float(notes, "min", 0.0f);
        const float hi = annotation_float(notes, "max", 1.0f);
        const float step = annotation_float(notes, "step", 1.0f);
        float value = read(index, 0) + ping_pong_direction_[index] * step * frame.frame_time_ms / 1000.0f;
        if (value >= hi) {
          value = hi;
          ping_pong_direction_[index] = -1.0f;
        } else if (value <= lo) {
          value = lo;
          ping_pong_direction_[index] = 1.0f;
        }
        write(index, 0, value);
        if (info.count() > 1) write(index, 1, ping_pong_direction_[index]);
        break;
      }
      case Source::kDate: {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        const float values[4] = {static_cast<float>(local.tm_year + 1900),
                                 static_cast<float>(local.tm_mon + 1), static_cast<float>(local.tm_mday),
                                 static_cast<float>(local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec)};
        set(index, values);
        break;
      }
      case Source::kMousePoint: {
        const float values[2] = {frame.mouse_x, frame.mouse_y};
        set(index, values);
        break;
      }
      case Source::kMouseDelta: {
        const float values[2] = {frame.mouse_dx, frame.mouse_dy};
        set(index, values);
        break;
      }
      case Source::kMouseButton: {
        const int button = static_cast<int>(annotation_float(notes, "keycode", 0.0f));
        write(index, 0,
              button >= 0 && button < 3 ? static_cast<float>((frame.mouse_buttons >> button) & 1u) : 0.0f);
        break;
      }
      case Source::kMouseWheel:
        write(index, 0, frame.mouse_wheel);
        break;
      case Source::kOverlayOpen:
      case Source::kOverlayActive:
        write(index, 0, frame.overlay_open ? 1.0f : 0.0f);
        break;
      case Source::kKey:         // Windows key codes are not mapped yet: reads as "not pressed".
      case Source::kDepthReady:  // No depth buffer until M5.
        write(index, 0, 0.0f);
        break;
    }
  }
}

}  // namespace pupshade::fx
