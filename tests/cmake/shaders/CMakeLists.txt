cmake_minimum_required(VERSION 3.23)
project(KumihimoShadersCheck LANGUAGES NONE)

# The host check-shaders.cmake builds: a set of a fill, a shape and an effect that share a module, a fill of its own and the
# shaped fills of the shape with both, compiled by the backend's host shader functions. SHAPED_FILLS limits those.
include("${KUMIHIMO_VULKAN_CMAKE_DIR}/KumihimoShaders.cmake")
set(combinations "")
if(SHAPED_FILLS)
    set(combinations SHAPED_FILLS ${SHAPED_FILLS})
endif()
kumihimo_add_shader_set(host_shaders OUTPUT_DIRECTORY shaders FILLS ripple.slang alone.slang SHAPES petal.slang EFFECTS sway.slang
    IDENTITY_PREFIX check. CPP_NAMESPACE check::shaders ${combinations})
add_custom_target(shaders_host ALL)
add_dependencies(shaders_host host_shaders)
