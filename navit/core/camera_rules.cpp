#include "core/camera_rules.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "core/countries.h"

namespace {

using enum CameraRule;

/* What isn't here isn't known. See docs/configuration/alerts.rst for the sources. */
constexpr std::pair<std::string_view, CameraRule> rules[] = {
    {"AT", Allowed},   {"BE", Allowed},   {"CZ", Allowed},   {"DK", Allowed},   {"ES", Allowed},   {"FI", Allowed},
    {"GB", Allowed},   {"HU", Allowed},   {"IE", Allowed},   {"LU", Allowed},   {"NL", Allowed},   {"PT", Allowed},
    {"RO", Allowed},   {"RS", Allowed},   {"SE", Allowed},   {"US", Allowed},   {"CH", Forbidden}, {"CY", Forbidden},
    {"DE", Forbidden}, {"KW", Forbidden}, {"LI", Forbidden}, {"MK", Forbidden}, {"TR", Forbidden}, {"FR", DangerZones},
};

}  // namespace

CameraRule camera_rule(int country) {
    const Country *known = country ? find_country(country) : nullptr;
    if (!known) return Unknown;
    const auto *found = std::ranges::find(rules, known->iso2, &std::pair<std::string_view, CameraRule>::first);
    return found == std::end(rules) ? Unknown : found->second;
}
