// kumihimo_mcp: what an MCP client starts to operate an application that already runs.
#include <kumihimo/agent_rpc/mcp.hpp>
#include <iostream>

int main(int argc, char** argv) {
    constexpr std::string_view usage =
        "Usage: kumihimo_mcp [--no-ui] <name>\n\n"
        "Serves the Model Context Protocol over standard input and output for the application of this user that\n"
        "listens at a name, such as kumihimo_settings_starter --native --agent-local <name>. The application may\n"
        "start later, end and start again. Ends when standard input closes.\n\n"
        "  --no-ui  Offer the application's own operations only, for one that exposes nothing of its UI.\n";
    const bool ui_tools = argc != 3 || std::string_view(argv[1]) != "--no-ui";
    const std::string_view name = argc == 2 ? argv[1] : !ui_tools ? argv[2] : "";
    if (name == "--help") {
        std::cout << usage;
        return 0;
    }
    if (name.empty() || name.front() == '-') {
        std::cerr << usage;
        return 2;
    }
    try {
        const auto failed = kumihimo::agent_rpc::mcp::relay_stdio(
            name, {.name = "kumihimo", .version = KUMIHIMO_VERSION, .ui_tools = ui_tools});
        for (const auto& item : failed) std::cerr << item.code << ": " << item.message << '\n';
        return failed.empty() ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
