#include <kumihimo/agent_rpc/server.hpp>
#include <iostream>
#include <sstream>

int main() {
    // Links the installed adapter without a UI: a closed queue answers a request and ends the call.
    kumihimo::agent::RequestQueue queue;
    queue.close();
    std::istringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ui.query\"}\n");
    std::ostringstream out;
    kumihimo::agent_rpc::serve(queue, in, out);
    if (out.str().find("\"reason\":\"closed\"") == std::string::npos) return 1;
    std::cout << "Installed agent_rpc consumer: a closed session refuses a request.\n";
    return 0;
}
