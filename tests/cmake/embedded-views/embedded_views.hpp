#pragma once
#include <optional>
#include <string>
#include <string_view>

// The checked document at this path within the views' root, such as "views/main.kumihimo", or no value when the
// executable holds none: a kumihimo::authoring::ViewSources. embed-views.cmake writes the definition.
std::optional<std::string> embedded_view(std::string_view file);
