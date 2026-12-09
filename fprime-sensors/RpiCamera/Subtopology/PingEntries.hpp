// ======================================================================
// \title  PingEntries.hpp
// \brief  Health ping limits of the RpiCamera subtopology
// ======================================================================
#ifndef RpiCamera_PingEntries_hpp
#define RpiCamera_PingEntries_hpp

namespace PingEntries {
// The component thread does not answer a ping during a capture, which lasts at
// most FRAME_TIMEOUT (default 10 s, limit 15 s) plus opening and starting the
// camera and the encode (about 1 s on a Raspberry Pi 5). The limits are in ping
// periods of the health component, which warns one period sooner; they cover
// the largest FRAME_TIMEOUT at 1 Hz with 9 s to spare. A deployment that pings
// faster raises them in proportion.
namespace RpiCamera_rpiCameraManager {
enum { WARN = 25, FATAL = 35 };
}
} // namespace PingEntries

#endif // RpiCamera_PingEntries_hpp
