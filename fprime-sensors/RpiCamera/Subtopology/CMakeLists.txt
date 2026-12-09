add_fprime_subdirectory("${CMAKE_CURRENT_LIST_DIR}/RpiCameraConfig")

# Subtopology/DataProductsConfig is not added here: it replaces the configuration of the
# standard Svc DataProducts subtopology, which only the project may decide. See the SDD.

register_fprime_module(
    INTERFACE
    AUTOCODER_INPUTS
        "${CMAKE_CURRENT_LIST_DIR}/Subtopology.fpp"
    HEADERS
        "${CMAKE_CURRENT_LIST_DIR}/SubtopologyTopologyDefs.hpp"
        "${CMAKE_CURRENT_LIST_DIR}/PingEntries.hpp"
    DEPENDS
        fprime-sensors_RpiCamera_Subtopology_RpiCameraConfig
        fprime-sensors_RpiCamera_Components_RpiCameraManager
)
