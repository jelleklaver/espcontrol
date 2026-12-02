#pragma once

// ESPHome-backed producers of device-local values (sensors, text sensors and
// climates) for PageLocalSensorRuntime.
// Include after button_grid_climate.h, whose climate_local_* helpers spell
// local climate state the way Home Assistant does.

#include <array>
#include <cmath>
#include <cstdio>

#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"
#endif
#include "page_local_sensor_runtime.h"

namespace espcontrol::pages {
#ifdef ESPHOME_ENTITY_SENSOR_COUNT
constexpr size_t LOCAL_NUMERIC_PRODUCERS = ESPHOME_ENTITY_SENSOR_COUNT;
#else
constexpr size_t LOCAL_NUMERIC_PRODUCERS = 0;
#endif
#ifdef ESPHOME_ENTITY_TEXT_SENSOR_COUNT
constexpr size_t LOCAL_TEXT_PRODUCERS = ESPHOME_ENTITY_TEXT_SENSOR_COUNT;
#else
constexpr size_t LOCAL_TEXT_PRODUCERS = 0;
#endif
#if defined(USE_CLIMATE) && defined(ESPHOME_ENTITY_CLIMATE_COUNT)
constexpr size_t LOCAL_CLIMATE_PRODUCERS = ESPHOME_ENTITY_CLIMATE_COUNT;
#else
constexpr size_t LOCAL_CLIMATE_PRODUCERS = 0;
#endif
// The producer table is sized by ESPHome's generated entity counts, not pages
// or configuration keys. Callback captures contain only a stable table index.
// Those records outlive every view/configuration owner and use no heap strings.
// Climates follow the text sensors in the index space and publish their
// state as one packed LOCAL_CLIMATE_ATTRIBUTE text, formatted when it changes.
template <size_t Numeric, size_t Text, size_t Climate = LOCAL_CLIMATE_PRODUCERS>
class PageESPHomeLocalSensorProvider final : public PageLocalSensorProvider {
 public:
  size_t capacity() const override {
    return Numeric + Text + Climate;
  }
  uint32_t resolve_climate(std::string_view key) const override {
#ifdef USE_CLIMATE
    char buffer[128];
    const auto& sources = esphome::App.get_climates();
    for (size_t i = 0; i < sources.size() && i < Climate; ++i) {
      const auto id = sources[i]->get_object_id_to(buffer);
      if (std::string_view(id.c_str(), id.size()) == key) return static_cast<uint32_t>(Numeric + Text + i);
    }
#endif
    (void)key;
    return NO_LOCAL_SENSOR;
  }
  uint32_t resolve(std::string_view key, bool text) const override {
    char buffer[128];
#ifdef USE_SENSOR
    if (!text) {
      const auto& sources = esphome::App.get_sensors();
      for (size_t i = 0; i < sources.size() && i < Numeric; ++i) {
        const auto id = sources[i]->get_object_id_to(buffer);
        if (std::string_view(id.c_str(), id.size()) == key) return static_cast<uint32_t>(i);
      }
    }
#endif
#ifdef USE_TEXT_SENSOR
    if (text) {
      const auto& sources = esphome::App.get_text_sensors();
      for (size_t i = 0; i < sources.size() && i < Text; ++i) {
        const auto id = sources[i]->get_object_id_to(buffer);
        if (std::string_view(id.c_str(), id.size()) == key) return static_cast<uint32_t>(Numeric + i);
      }
    }
#endif
    (void)key;
    (void)text;
    (void)buffer;
    return NO_LOCAL_SENSOR;
  }
  bool watch(uint32_t index) override {
    if (index >= Numeric + Text + Climate) return false;
    auto& state = states()[index];
    if (state.attached) return true;
    (void)state;
#ifdef USE_SENSOR
    if (index < Numeric) {
      const auto& sources = esphome::App.get_sensors();
      if (index >= sources.size()) return false;
      sources[index]->add_on_state_callback([index](float) { reported(index); });
      state.attached = true;
      return true;
    }
#endif
#ifdef USE_TEXT_SENSOR
    if (index >= Numeric && index < Numeric + Text) {
      const auto& sources = esphome::App.get_text_sensors();
      if (index - Numeric >= sources.size()) return false;
      sources[index - Numeric]->add_on_state_callback([index](const std::string&) { reported(index); });
      state.attached = true;
      return true;
    }
#endif
#ifdef USE_CLIMATE
    if (index >= Numeric + Text) {
      const auto& sources = esphome::App.get_climates();
      if (index - Numeric - Text >= sources.size()) return false;
      format_climate(index);
      sources[index - Numeric - Text]->add_on_state_callback([index](esphome::climate::Climate&) {
        format_climate(index);
        reported(index);
      });
      state.attached = true;
      return true;
    }
#endif
    return false;
  }
  PageLocalSensorSample read(uint32_t index) const override {
    if (index >= Numeric + Text + Climate) return {};
#ifdef USE_SENSOR
    if (index < Numeric) {
      const auto& sources = esphome::App.get_sensors();
      if (index >= sources.size()) return {};
      return {states()[index].revision, sources[index]->state, {}};
    }
#endif
#ifdef USE_TEXT_SENSOR
    if (index >= Numeric && index < Numeric + Text) {
      const auto& sources = esphome::App.get_text_sensors();
      if (index - Numeric >= sources.size()) return {};
      const auto& text = sources[index - Numeric]->state;
      return {states()[index].revision, {}, std::string_view(text.data(), text.size())};
    }
#endif
    if (index >= Numeric + Text)
      return {states()[index].revision, {}, climate_texts()[index - Numeric - Text].data()};
    return {};
  }
  size_t fixed_bytes() const override {
    return sizeof(*this) + sizeof(states()) + sizeof(climate_texts());
  }
  size_t callbacks() const override {
    size_t count = 0;
    for (const auto& state : states()) count += state.attached;
    return count;
  }

 private:
  struct Producer {
    uint64_t revision{1};
    bool attached{false};
  };
  static auto& states() {
    static std::array<Producer, Numeric + Text + Climate> records;
    return records;
  }
  // "mode|action|target|current|low|high" with 0.1 degree temperatures.
  static auto& climate_texts() {
    static std::array<std::array<char, 64>, Climate> texts{};
    return texts;
  }
  static void format_climate(uint32_t index) {
#ifdef USE_CLIMATE
    auto* climate = esphome::App.get_climates()[index - Numeric - Text];
    const auto traits = climate->get_traits();
    const bool range =
        traits.has_feature_flags(esphome::climate::CLIMATE_SUPPORTS_TWO_POINT_TARGET_TEMPERATURE);
    const std::string action = traits.has_feature_flags(esphome::climate::CLIMATE_SUPPORTS_ACTION)
                                   ? climate_local_action_to_string(climate->action)
                                   : "";
    char target[16] = "", current[16] = "", low[16] = "", high[16] = "";
    const auto put = [](char (&text)[16], float value) {
      if (std::isfinite(value)) std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(value));
    };
    if (range) {
      put(low, climate->target_temperature_low);
      put(high, climate->target_temperature_high);
    } else {
      put(target, climate->target_temperature);
    }
    put(current, climate->current_temperature);
    auto& text = climate_texts()[index - Numeric - Text];
    std::snprintf(text.data(), text.size(), "%s|%s|%s|%s|%s|%s",
                  climate_local_mode_to_string(climate->mode).c_str(), action.c_str(), target, current, low,
                  high);
#else
    (void)index;
#endif
  }
  static void reported(uint32_t index) {
    auto& revision = states()[index].revision;
    if (++revision == 0) ++revision;
  }
};
inline PageLocalSensorProvider& esphome_local_sensor_provider() {
  static PageESPHomeLocalSensorProvider<LOCAL_NUMERIC_PRODUCERS, LOCAL_TEXT_PRODUCERS> provider;
  return provider;
}
}  // namespace espcontrol::pages
