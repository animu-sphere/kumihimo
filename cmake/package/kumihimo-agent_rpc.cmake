# The agent_rpc component of an installed Kumihimo, included by
# kumihimoConfig.cmake when requested: kumihimo::agent_rpc. Needs nothing
# beyond core. Sets kumihimo_agent_rpc_FOUND.
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoAgentRpcTargets.cmake")
set(kumihimo_agent_rpc_FOUND TRUE)
