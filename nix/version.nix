# The LibrePaint release version.
builtins.head (
  builtins.match ".*LIBREPAINT_VERSION_STRING \"([^\"]+)\".*" (
    builtins.readFile ../cmake/LibrePaintVersion.cmake
  )
)
