include(FetchContent)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
set(VK_BOOTSTRAP_TEST OFF CACHE BOOL "" FORCE)
set(VK_BOOTSTRAP_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
  URL https://codeload.github.com/glfw/glfw/tar.gz/7b6aead9fb88b3623e3b3725ebb42670cbe4c579
  URL_HASH SHA256=169d49096e339caabbc12e1762273c5cb9130a535a282ba46cf5c14ab6e55694
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_Declare(vk_bootstrap
  URL https://codeload.github.com/charles-lunarg/vk-bootstrap/tar.gz/5836b6cb94bb42102757d13e0cdeacda9df5f0d4
  URL_HASH SHA256=fa11c46f7060c783a8e539a18f43db93ff76f304d096439d4413139c33a9c4ad
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_MakeAvailable(glfw vk_bootstrap)
