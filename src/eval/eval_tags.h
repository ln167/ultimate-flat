#pragma once
// Canonical predefined tag vocabulary for visual evaluation.
// Stored as strings in JSON. This list populates UI buttons.
// Users can type custom tags in notes — these are just the common ones.

namespace eval_tags {

constexpr const char* LOOKS_REALISTIC     = "looks_realistic";
constexpr const char* FRAGMENTS_TOO_SMALL = "fragments_too_small";
constexpr const char* FRAGMENTS_TOO_BIG   = "fragments_too_big";
constexpr const char* NOT_ENOUGH_BREAKING = "not_enough_breaking";
constexpr const char* TOO_MUCH_BREAKING   = "too_much_breaking";
constexpr const char* FLOATY_NO_WEIGHT    = "floaty_no_weight";
constexpr const char* JITTER_UNSTABLE     = "jitter_unstable";
constexpr const char* PENETRATION         = "penetration";
constexpr const char* WRONG_DIRECTION     = "wrong_direction";
constexpr const char* TOO_SLOW            = "too_slow";
constexpr const char* TOO_FAST            = "too_fast";
constexpr const char* POPS_OR_TELEPORTS   = "pops_or_teleports";
constexpr const char* SEAMS_VISIBLE       = "seams_visible";
constexpr const char* SETTLED_WRONG       = "settled_wrong";
constexpr const char* GOOD_ENOUGH         = "good_enough_for_now";

constexpr const char* ALL[] = {
    LOOKS_REALISTIC, FRAGMENTS_TOO_SMALL, FRAGMENTS_TOO_BIG,
    NOT_ENOUGH_BREAKING, TOO_MUCH_BREAKING, FLOATY_NO_WEIGHT,
    JITTER_UNSTABLE, PENETRATION, WRONG_DIRECTION,
    TOO_SLOW, TOO_FAST, POPS_OR_TELEPORTS,
    SEAMS_VISIBLE, SETTLED_WRONG, GOOD_ENOUGH,
};
constexpr int ALL_COUNT = sizeof(ALL) / sizeof(ALL[0]);

} // namespace eval_tags
