// ======================================================================
// \title  SubtopologyTopologyDefs.hpp
// \brief  Definitions the RpiCamera subtopology needs in the topology of a
// deployment
// ======================================================================
#ifndef RpiCamera_SubtopologyTopologyDefs_hpp
#define RpiCamera_SubtopologyTopologyDefs_hpp

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/Camera.hpp"

namespace RpiCamera {
//! The subtopology needs no state from the deployment
struct SubtopologyState {};

struct TopologyState {
  SubtopologyState rpiCamera;
};
} // namespace RpiCamera
#endif // RpiCamera_SubtopologyTopologyDefs_hpp
