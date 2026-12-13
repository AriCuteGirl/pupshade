#pragma once

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

#include "effect_module.hpp"

/// The uniform block of one ReShade FX effect: what the menu shows for each
/// variable, the values the user picked, and the "source" values (timer,
/// frame count, mouse...) refreshed every frame. Pure CPU, unit-tested.
namespace pupshade::fx {

/// How the menu edits a uniform, from its ui_type annotation.
enum class UiType { kNone, kSlider, kDrag, kInput, kColor, kCombo, kRadio, kList, kCheckbox };

/// Values ReShade fills in by itself, from the `source` annotation.
enum class Source {
  kNone,
  kTimer,
  kFrameTime,
  kFrameCount,
  kRandom,
  kPingPong,
  kDate,
  kMousePoint,
  kMouseDelta,
  kMouseButton,
  kMouseWheel,
  kOverlayOpen,
  kOverlayActive,
  kKey,
  kDepthReady,
  kUnsupported,
};

enum class ValueKind { kFloat, kInt, kUint, kBool };

/// One uniform variable as the menu and settings see it.
struct UniformInfo {
  std::string name;
  std::string label;  // ui_label, or the name
  std::string tooltip;
  std::string category;
  std::string units;
  UiType ui = UiType::kNone;
  float ui_min = 0.0f;
  float ui_max = 1.0f;
  float ui_step = 0.0f;            // 0 = no step given
  bool has_range = false;          // ui_min or ui_max was given
  std::vector<std::string> items;  // ui_items for combo/radio/list
  ValueKind kind = ValueKind::kFloat;
  uint32_t rows = 1;  // vector size (or matrix rows)
  uint32_t cols = 1;  // matrix columns
  uint32_t array_length = 1;
  Source source = Source::kNone;
  std::string source_name;  // the raw `source` text, for messages
  bool hidden = false;
  /// rows * cols * array_length, the number of values get()/set() use.
  uint32_t count() const { return rows * cols * array_length; }
  /// True when the user can change it (no source, not hidden).
  bool editable() const { return source == Source::kNone && !hidden; }
};

/// Everything the per-frame sources need.
struct FrameInfo {
  double timer_ms = 0.0;
  float frame_time_ms = 0.0f;
  uint32_t frame_count = 0;
  float mouse_x = 0.0f;
  float mouse_y = 0.0f;
  float mouse_dx = 0.0f;
  float mouse_dy = 0.0f;
  uint32_t mouse_buttons = 0;  // bit 0 left, 1 right, 2 middle
  float mouse_wheel = 0.0f;
  bool overlay_open = false;
};

class Uniforms {
 public:
  explicit Uniforms(const reshadefx::effect_module& module);

  const std::vector<UniformInfo>& infos() const { return infos_; }
  /// Index of the uniform called `name`, or -1.
  int find(const std::string& name) const;

  /// The values of uniform `index` as floats, flattened (array, then row, then column).
  std::vector<float> get(size_t index) const;
  /// Sets the values of uniform `index`; extra values are ignored, missing ones kept.
  /// Integers are rounded, booleans are value != 0.
  void set(size_t index, std::span<const float> values);
  /// Back to the shader's initializer (or zero).
  void reset(size_t index);
  bool is_default(size_t index) const;

  /// Refreshes every `source` uniform for this frame.
  void update_sources(const FrameInfo& frame);

  /// The bytes to upload, laid out like the shader's uniform block.
  std::span<const uint8_t> data() const { return data_; }

 private:
  /// Byte offset of flattened value `i` of uniform `index` (arrays and matrix
  /// rows are 16-byte aligned in the block).
  size_t byte_offset(size_t index, uint32_t i) const;
  void write(size_t index, uint32_t i, float value);
  float read(size_t index, uint32_t i) const;

  std::vector<UniformInfo> infos_;
  std::vector<reshadefx::uniform> uniforms_;
  std::vector<uint8_t> data_;
  std::vector<float> ping_pong_direction_;
  std::mt19937 random_{std::random_device{}()};
};

/// Annotation helpers (missing annotation = fallback).
std::string annotation_string(const std::vector<reshadefx::annotation>& list, const std::string& name);
float annotation_float(const std::vector<reshadefx::annotation>& list, const std::string& name,
                       float fallback = 0.0f, int component = 0);
bool has_annotation(const std::vector<reshadefx::annotation>& list, const std::string& name);

}  // namespace pupshade::fx
