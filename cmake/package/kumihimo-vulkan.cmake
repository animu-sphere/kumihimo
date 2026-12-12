# The vulkan component of an installed Kumihimo, included by kumihimoConfig.cmake
# when requested. Sets kumihimo_vulkan_FOUND, or kumihimo_vulkan_NOT_FOUND_MESSAGE.
if(CMAKE_VERSION VERSION_LESS 3.23)
    set(kumihimo_vulkan_NOT_FOUND_MESSAGE "needs CMake 3.23 or newer to check the Vulkan SDK version")
    return()
endif()
if(NOT TARGET Vulkan::Vulkan)
    find_package(Vulkan 1.3 QUIET)
endif()
if(NOT TARGET Vulkan::Vulkan)
    set(kumihimo_vulkan_NOT_FOUND_MESSAGE
        "needs the Vulkan 1.3 headers and loader: find_package(Vulkan 1.3) found none (set VULKAN_SDK, or Vulkan_INCLUDE_DIR and Vulkan_LIBRARY)")
    return()
endif()
include("${CMAKE_CURRENT_LIST_DIR}/kumihimoVulkanTargets.cmake")
set(kumihimo_vulkan_FOUND TRUE)
