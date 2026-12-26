cmake_minimum_required(VERSION 3.23)
project(KumihimoShadersCheck LANGUAGES NONE)

# The host check-shaders.cmake builds: a fill and a shape that share a module, the shaped fill of both and a
# fill of its own, compiled by the backend's host shader functions.
include("${KUMIHIMO_VULKAN_CMAKE_DIR}/KumihimoShaders.cmake")
set(shaders "${CMAKE_CURRENT_BINARY_DIR}/shaders")
kumihimo_add_procedural_fill(ripple ripple.slang "${shaders}/ripple.spv")
kumihimo_add_custom_shape(petal petal.slang "${shaders}/petal.spv")
kumihimo_add_shaped_fill(petal_ripple petal.slang ripple.slang "${shaders}/petal-ripple.spv")
kumihimo_add_procedural_fill(alone alone.slang "${shaders}/alone.spv")
add_custom_target(shaders_host ALL)
add_dependencies(shaders_host ripple petal petal_ripple alone)
