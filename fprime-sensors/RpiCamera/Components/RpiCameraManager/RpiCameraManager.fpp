module RpiCamera {

    @ Why an image capture failed
    enum FailReason : U8 {
        BUSY = 0 @< An earlier capture has not ended
        INVALID_SETTING = 1 @< A parameter holds a value outside its range
        NO_CAMERA = 2 @< The camera library lists no camera
        CAMERA_ERROR = 3 @< A camera or JPEG library call failed, or the frame is in error or incomplete
        TIMEOUT = 4 @< No frame arrived within FRAME_TIMEOUT
        NO_CONTAINER = 5 @< No data product container of the requested size is available
        IMAGE_TOO_LARGE = 6 @< The JPEG does not fit the container
    }

    @ Step of a capture that failed
    enum FailStep : U8 {
        RECEIVE = 0 @< Receipt of the command
        SETTINGS = 1 @< Reading and checking the parameters
        DETECT = 2 @< Listing the cameras
        OPEN = 3 @< Opening the camera
        CONFIGURE = 4 @< Configuring the camera
        START = 5 @< Starting the camera
        FRAME = 6 @< Waiting for the frame
        CONTAINER = 7 @< Requesting the data product container
        ENCODE = 8 @< Encoding the JPEG into the container
    }

    @ Parameter a capture found outside its range
    enum Setting : U8 {
        IMAGE_WIDTH = 0
        IMAGE_HEIGHT = 1
        JPEG_QUALITY = 2
        EXPOSURE_TIME = 3
        ANALOG_GAIN = 4
        BRIGHTNESS = 5
        CONTRAST = 6
        SATURATION = 7
        SHARPNESS = 8
        SETTLE_FRAMES = 9
        FRAME_TIMEOUT = 10
        IMAGE_SIZE_LIMIT = 11
    }

    @ What an image data product says about its image
    struct ImageInfo {
        width: U32 @< Image width in pixels
        height: U32 @< Image height in pixels
        quality: U8 @< JPEG quality the image was encoded with
        exposureTime: U32 @< Exposure time of the frame in microseconds, as the camera reports it; 0: not reported
        analogGain: F32 @< Analog gain of the frame, as the camera reports it; 0: not reported
    }

    @ Captures JPEG images from a Raspberry Pi camera through libcamera and emits them as data products
    active component RpiCameraManager {

        # ----------------------------------------------------------------------
        # Ports
        # ----------------------------------------------------------------------

        @ Health ping
        async input port pingIn: Svc.Ping drop

        @ Health ping reply
        output port pingOut: Svc.Ping

        @ Work of one capture, on the component thread.
        internal port capture(
            opCode: FwOpcodeType @< Opcode of the command the capture answers
            cmdSeq: U32 @< Sequence number of that command
        )

        # ----------------------------------------------------------------------
        # Commands
        # ----------------------------------------------------------------------

        @ Capture one image and emit it as a data product
        guarded command TAKE_IMAGE()

        # ----------------------------------------------------------------------
        # Events
        # ----------------------------------------------------------------------

        @ A TAKE_IMAGE command is accepted; the capture begins
        event CaptureStarted() severity activity low format "Capturing an image"

        @ An image was captured and its data product sent
        event ImageCaptured(
            width: U32 @< Image width in pixels
            height: U32 @< Image height in pixels
            $size: FwSizeType @< Size of the JPEG in bytes
        ) severity activity high format "Captured {} x {} pixels, {} bytes"

        @ A TAKE_IMAGE command failed; no data product is sent
        event CaptureFailed(
            reason: FailReason @< Why the capture failed
            step: FailStep @< Step that failed
            code: I32 @< Negative errno of the failing camera step, or the positive libjpeg message code at ENCODE; else 0
        ) severity warning high format "Capture failed: {} at {} code {}"

        @ A capture found a parameter outside its range
        event InvalidSetting(
            setting: Setting @< The parameter
        ) severity warning low format "Camera setting {} is outside its range"

        # ----------------------------------------------------------------------
        # Data products
        # ----------------------------------------------------------------------

        @ Data product get port
        product get port productGetOut

        @ Data product send port
        product send port productSendOut

        @ Returns the buffer of a container that is not sent (a capture that failed
        @ after the container was obtained) to the buffer manager it came from
        output port containerReturnOut: Fw.BufferSend

        @ Description of the image; first record of the container
        product record ImageInfoRecord: ImageInfo id 0

        @ The JPEG; second and last record of the container
        product record JpegRecord: U8 array id 1

        @ One image
        product container Image id 0 default priority 10

        # ----------------------------------------------------------------------
        # Telemetry
        # ----------------------------------------------------------------------

        @ Images captured and sent as data products since start
        telemetry ImagesCaptured: U32

        @ TAKE_IMAGE commands that failed since start
        telemetry CaptureFailures: U32

        @ Size of the last JPEG in bytes
        telemetry LastImageSize: FwSizeType

        # ----------------------------------------------------------------------
        # Parameters: read at the start of each capture
        # ----------------------------------------------------------------------

        @ Image width in pixels: even, 2 to 65500, and a size the camera provides
        param IMAGE_WIDTH: U32 default 1920

        @ Image height in pixels: even, 2 to 65500, and a size the camera provides
        param IMAGE_HEIGHT: U32 default 1080

        @ JPEG quality, 1 (smallest file) to 100 (best image)
        param JPEG_QUALITY: U8 default 90

        @ Exposure time in microseconds; 0 lets the camera choose
        param EXPOSURE_TIME: U32 default 0

        @ Analog gain of the sensor, 1.0 and above; 0 lets the camera choose
        param ANALOG_GAIN: F32 default 0.0

        @ Brightness, -1.0 to 1.0; 0.0 leaves the image unchanged
        param BRIGHTNESS: F32 default 0.0

        @ Contrast, 0.0 to 32.0; 1.0 leaves the image unchanged
        param CONTRAST: F32 default 1.0

        @ Colour saturation, 0.0 (greyscale) to 32.0; 1.0 leaves the image unchanged
        param SATURATION: F32 default 1.0

        @ Sharpness, 0.0 to 16.0; 1.0 is the camera's normal sharpening
        param SHARPNESS: F32 default 1.0

        @ Frames discarded before the kept one, while exposure and white balance settle, 0 to 1000
        param SETTLE_FRAMES: U32 default 10

        @ Longest wait for the kept frame in milliseconds, 1 to 15000
        param FRAME_TIMEOUT: U32 default 10000

        @ Largest JPEG in bytes the container is requested for, 1024 to 67108864;
        @ 0 requests IMAGE_WIDTH x IMAGE_HEIGHT / 2 + 65536 bytes
        param IMAGE_SIZE_LIMIT: U32 default 0

        ###############################################################################
        # Standard AC Ports: Required for Channels, Events, Commands, and Parameters  #
        ###############################################################################
        @ Port for requesting the current time
        time get port timeCaller

        @ Port for sending command registrations
        command reg port cmdRegOut

        @ Port for receiving commands
        command recv port cmdIn

        @ Port for sending command responses
        command resp port cmdResponseOut

        @ Port for sending textual representation of events
        text event port logTextOut

        @ Port for sending events to downlink
        event port logOut

        @ Port for sending telemetry channels to downlink
        telemetry port tlmOut

        @ Port to return the value of a parameter
        param get port prmGetOut

        @ Port to set the value of a parameter
        param set port prmSetOut
    }
}
