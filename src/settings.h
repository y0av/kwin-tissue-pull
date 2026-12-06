#pragma once

#include <algorithm>
#include <span>
#include <string_view>

namespace tissuepull
{

enum class Format {
    Number,
    Milliseconds,
    RestoreMilliseconds,
    Pixels,
    Percent,
    Multiplier,
    PlusPercent,
};

struct Setting
{
    const char *key;
    const char *label;
    const char *group;
    double min;
    double max;
    double step;
    double defaultValue;
    Format format;
    const char *tip;
};

inline constexpr Setting settings[] = {
    {"Duration", "Minimize duration", "Timing", 100, 1600, 10, 250, Format::Milliseconds,
     "Scaled by the global animation speed."},
    {"RestoreRatio", "Restore duration", "Timing", 0.4, 1.6, 0.05, 1.0, Format::RestoreMilliseconds,
     "Restoring plays the minimize backwards."},
    {"Acceleration", "Acceleration", "Timing", 1, 4, 0.1, 1.2, Format::Number,
     "1 pulls steadily from the start. Higher pinches slowly and yanks at the end."},

    {"PinchInset", "Pinch inset", "Pull", 0, 0.9, 0.01, 0.12, Format::Percent,
     "Where the window is grabbed. 0 is the edge point nearest the icon; higher moves toward the window centre."},
    {"PinchSize", "Pinch size", "Pull", 4, 120, 1, 30, Format::Pixels,
     "Radius of the gathered patch on a 900×580 window. Scales with window size."},
    {"Lift", "Lift", "Pull", 0, 400, 5, 130, Format::Pixels,
     "How high the pinch rises before it dives into the hole, on a 900×580 window. 0 drags it flat."},
    {"TentWidth", "Tent width", "Pull", 0, 3, 0.05, 1, Format::Number,
     "How far the cloth spreads under the lifted pinch. Higher means less of the window slides early."},
    {"HoleSize", "Hole radius", "Pull", 4, 60, 1, 15, Format::Pixels, nullptr},

    {"Bend", "Bend stiffness", "Cloth", 0, 1, 0.01, 0.3, Format::Percent,
     "Low gives many small folds like tissue, high gives a few broad folds like paper."},
    {"Grip", "Desk grip", "Cloth", 0, 1, 0.01, 0.6, Format::Percent,
     "How much cloth lying on the desktop resists sliding, so the sheet bunches up instead of moving as one piece."},
    {"Gravity", "Gravity", "Cloth", 0, 40000, 500, 20000, Format::Number,
     "Pulls lifted cloth back down. Scales with window size."},
    {"Drag", "Air drag", "Cloth", 0, 12, 0.1, 2, Format::Number, nullptr},
    {"Slack", "Slack", "Cloth", 1, 1.15, 0.005, 1.02, Format::PlusPercent,
     "How far the cloth may trail behind the pull. Higher gives floppier corners."},

    {"Perspective", "Camera distance", "Look", 0.6, 6, 0.1, 2.4, Format::Multiplier,
     "In screen heights. Lower gives a stronger 3D effect."},
    {"Light", "Fold shading", "Look", 0, 2, 0.01, 1, Format::Number, nullptr},
    {"Sheen", "Sheen", "Look", 0, 1.5, 0.01, 0.35, Format::Number, "Highlights on folds."},
    {"Crumple", "Fine creases", "Look", 0, 2, 0.01, 0.45, Format::Number, "Small creases where the cloth is squeezed."},
    {"Crease", "Crease shading", "Look", 0, 1, 0.01, 0.45, Format::Percent, "Darkening where the cloth bunches up."},
    {"BackSide", "Back side", "Look", 0, 1, 0.01, 0.55, Format::Percent,
     "How paper-like the back of the window looks when it flips over."},
    {"Shadow", "Shadow", "Look", 0, 1, 0.01, 0.6, Format::Percent, nullptr},
    {"HoleDark", "Hole visibility", "Look", 0, 1, 0.01, 0.9, Format::Percent, nullptr},

    {"MaxSheetSize", "Largest simulated size", "Advanced", 0.6, 3, 0.05, 1.4, Format::Multiplier,
     "Relative to a 900×580 window. Bigger windows shrink to this size while the pinch lifts, then get pulled."},
    {"Resolution", "Simulation points across", "Advanced", 16, 96, 2, 32, Format::Number,
     "Finer gives smaller folds. Cost grows with the square."},
    {"SimFrames", "Stored frames", "Advanced", 16, 96, 4, 48, Format::Number, nullptr},
    {"Substeps", "Solver steps per frame", "Advanced", 2, 12, 1, 5, Format::Number, "Too few makes the cloth rubbery."},
    {"Subdivision", "Mesh subdivision", "Advanced", 1, 6, 1, 4, Format::Number, nullptr},
};

inline const Setting *findSetting(std::string_view key)
{
    for (const Setting &s : settings) {
        if (key == s.key) {
            return &s;
        }
    }
    return nullptr;
}

inline double clampSetting(const Setting &s, double value)
{
    return std::clamp(value, s.min, s.max);
}

struct PresetValue
{
    const char *key;
    double value;
};

struct Preset
{
    const char *name;
    std::span<const PresetValue> values; // on top of the defaults
};

inline constexpr PresetValue silkValues[] = {
    {"Bend", 0.06}, {"Grip", 0.3}, {"Drag", 1}, {"Lift", 210}, {"Gravity", 12000},
    {"Crumple", 0.15}, {"Crease", 0.25}, {"Sheen", 0.9}, {"Slack", 1.05},
};
inline constexpr PresetValue paperValues[] = {
    {"Bend", 0.85}, {"Grip", 0.9}, {"Lift", 90}, {"Crumple", 1.2}, {"Crease", 0.7}, {"Sheen", 0.15}, {"BackSide", 0.8},
};
inline constexpr PresetValue drainValues[] = {
    {"Lift", 0}, {"PinchInset", 0}, {"Grip", 0.5}, {"Acceleration", 2.0},
};
inline constexpr Preset presets[] = {
    {"Tissue", {}},
    {"Silk", silkValues},
    {"Paper", paperValues},
    {"Drain", drainValues},
};

inline double presetValue(const Preset &preset, const Setting &s)
{
    for (const PresetValue &v : preset.values) {
        if (std::string_view(v.key) == s.key) {
            return v.value;
        }
    }
    return s.defaultValue;
}

} // namespace tissuepull
