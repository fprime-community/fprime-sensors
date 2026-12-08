####
# Optional. Replaces the configuration of the standard Svc DataProducts subtopology so
# that its buffer manager holds buffers large enough for an image. A project opts in with
#
#   add_fprime_subdirectory("<fprime-sensors>/RpiCamera/Subtopology/DataProductsConfig")
#
# before its deployment, or copies DataProductsConfig.fpp into its own configuration.
####
register_fprime_config(
    INTERFACE
    CONFIGURATION_OVERRIDES
        "${CMAKE_CURRENT_LIST_DIR}/DataProductsConfig.fpp"
)
