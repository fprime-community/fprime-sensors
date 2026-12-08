module RpiCamera {
    module SubtopologyConfig {
        @ Base id of the subtopology; the instances are offsets from it
        constant BASE_ID = 0xD1000000

        @ Messages the camera queue holds: one capture and pings
        constant QUEUE_SIZE = 5

        @ Stack of the camera thread in bytes: libcamera and libjpeg run on it
        constant STACK_SIZE = 1024 * 1024

        @ Priority of the camera thread
        constant PRIORITY = 30
    }
}
