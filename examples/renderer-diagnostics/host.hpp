#pragma once

#include "panel.hpp"
#include <kumihimo/commands/execution.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/render/paint.hpp>
#include <set>

namespace diagnostics {
struct View {
    kumihimo::CommandSnapshot commands;
    std::unique_ptr<kumihimo::UiTree> tree;
    std::vector<kumihimo::ResolvedStyle> styles;
    kumihimo::LayoutResult layout;
    kumihimo::InspectionSnapshot inspection;
    kumihimo::UiDrawList paint;
    kumihimo::HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    kumihimo::SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
};

// A synchronous synthetic host. Returned preparation errors retain the accepted view.
// Keep the host and its borrowed text service on the creating UI thread.
class Host final {
public:
    static kumihimo::Result<std::unique_ptr<Host>> open(Snapshot, kumihimo::TextShaper&);
    const View& view() const { return *accepted_; }
    const Snapshot& snapshot() const { return snapshot_; }
    const Disclosure& disclosure() const { return disclosure_; }
    kumihimo::Point offset() const { return offset_; }
    std::optional<std::string> focused() const;
    std::size_t disclosure_requests() const { return disclosure_requests_; }
    const Numeric& numeric() const { return numeric_; }
    const Numeric& ambient() const { return ambient_; }
    const KeyDirection& key_direction() const { return key_direction_; }
    const Numeric& numeric(NumericField) const;
    const Msaa& msaa() const { return msaa_; }
    const Outlines& outlines() const { return outlines_; }
    const SceneLights& scene_lights() const { return scene_lights_; }
    const MaterialView& material_view() const { return material_view_; }
    std::size_t setting_attempts() const { return setting_attempts_; }
    std::size_t setting_changes() const { return setting_changes_; }
    std::size_t draft_requests() const { return draft_requests_; }
    std::size_t camera_events() const { return camera_events_; }
    // Arbitration reports consumed errors separately from successful consumption.
    bool last_consumed() const { return last_consumed_; }
    kumihimo::Result<bool> route(const kumihimo::InputEvent&, kumihimo::CommandSource, kumihimo::TextShaper&);
    kumihimo::Result<bool> outlines_eligibility(bool, kumihimo::TextShaper&);
    kumihimo::Result<kumihimo::CommandInvocation> request_outlines(std::string field, bool, kumihimo::CommandSource);
    kumihimo::Result<bool> scene_lights_eligibility(bool, kumihimo::TextShaper&);
    kumihimo::Result<kumihimo::CommandInvocation> request_scene_lights(std::string field, bool,
                                                                       kumihimo::CommandSource);
    kumihimo::Result<bool> material_view_eligibility(bool, kumihimo::TextShaper&);
    kumihimo::Result<kumihimo::CommandInvocation> request_material_view(std::string field, std::string value,
                                                                        kumihimo::CommandSource);
    kumihimo::Result<bool> numeric_eligibility(bool, kumihimo::TextShaper&);
    kumihimo::Result<bool> numeric_eligibility(NumericField, bool, kumihimo::TextShaper&);
    kumihimo::Result<bool> msaa_capabilities(std::vector<unsigned> supported, bool enabled, kumihimo::TextShaper&);
    kumihimo::Result<kumihimo::CommandInvocation> request_edit(const kumihimo::TextEditRequest&,
                                                               kumihimo::CommandSource);
    kumihimo::Result<kumihimo::CommandInvocation> request_edit(NumericField, const kumihimo::TextEditRequest&,
                                                               kumihimo::CommandSource);
    kumihimo::Result<kumihimo::CommandInvocation> request_value(std::string field, double, kumihimo::CommandSource);

    kumihimo::Result<bool> refresh(Snapshot, kumihimo::TextShaper&);
    // Three eligibility flags are useful for host capability changes.
    kumihimo::Result<bool> eligibility(std::array<bool, 3>, kumihimo::TextShaper&);
    kumihimo::Result<bool> input(const kumihimo::InputEvent&, kumihimo::CommandSource, kumihimo::TextShaper&);
    kumihimo::Result<bool> invoke(const std::string& author_id, kumihimo::CommandSource, kumihimo::TextShaper&);
    kumihimo::Result<kumihimo::CommandInvocation> request(const std::string& author_id, kumihimo::CommandSource);
    kumihimo::Result<kumihimo::CommandExecution> execute(const kumihimo::CommandInvocation&, kumihimo::TextShaper&);

private:
    explicit Host(kumihimo::CommandRegistry registry) : registry_(std::move(registry)) {}
    kumihimo::Result<View> stage(const Snapshot&, const Disclosure&, kumihimo::Point, kumihimo::FocusDispatcher,
                                 bool reveal, std::array<bool, 3>, const Numeric&, const Msaa&, const Outlines&,
                                 const SceneLights&, const Numeric& ambient, const MaterialView&, const KeyDirection&,
                                 kumihimo::TextShaper&);
    void accept(View, Snapshot, Disclosure, kumihimo::FocusDispatcher, std::array<bool, 3>, Numeric, Msaa, Outlines,
                SceneLights, Numeric ambient, MaterialView, KeyDirection);
    kumihimo::Result<bool> operate(const kumihimo::ActionRequest&, kumihimo::CommandSource, kumihimo::TextShaper&);

    kumihimo::authoring::Session session_;
    kumihimo::CommandRegistry registry_;
    kumihimo::CommandExecutor executor_;
    Snapshot snapshot_;
    Disclosure disclosure_;
    Numeric numeric_;
    Numeric ambient_{0.5};
    Msaa msaa_;
    Outlines outlines_;
    SceneLights scene_lights_;
    MaterialView material_view_;
    KeyDirection key_direction_;
    std::array<bool, 3> eligible_{true, true, true};
    kumihimo::Point offset_;
    kumihimo::FocusDispatcher focus_;
    kumihimo::PointerDispatcher pointers_;
    std::optional<View> accepted_;
    std::uint64_t generation_ = 0, sequence_ = 0;
    std::optional<std::chrono::microseconds> timestamp_;
    std::size_t disclosure_requests_ = 0;
    std::size_t setting_attempts_ = 0, setting_changes_ = 0, draft_requests_ = 0, camera_events_ = 0;
    bool last_consumed_ = false;
    std::set<std::uint32_t> claimed_, outside_;
};
} // namespace diagnostics
