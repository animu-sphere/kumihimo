#pragma once

#include <kumihimo/replay/replay.hpp>

namespace kumihimo::detail {

// Version, step-count, and environment checks shared by playback and Replay JSON v1.
std::vector<Diagnostic> check_recording(const ReplayRecording&);
std::vector<Diagnostic> check_host_slot(const ReplayHostSlot&, const std::string& path);
std::vector<Diagnostic> check_text_editing(const ReplayTextEditing&, const std::string& path);

} // namespace kumihimo::detail
