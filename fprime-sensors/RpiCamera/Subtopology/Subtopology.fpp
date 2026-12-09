module RpiCamera {

    @ Captures JPEG images and emits them as data products
    instance rpiCameraManager: RpiCamera.RpiCameraManager base id RpiCamera.SubtopologyConfig.BASE_ID + 0x00001000 \
        queue size RpiCamera.SubtopologyConfig.QUEUE_SIZE \
        stack size RpiCamera.SubtopologyConfig.STACK_SIZE \
        priority RpiCamera.SubtopologyConfig.PRIORITY \
    {
        phase Fpp.ToCpp.Phases.configComponents """
        RpiCamera::rpiCameraManager.configure(RpiCamera::getCamera());
        """
    }

    @ The camera alone. Data products are handled by the standard Svc DataProducts
    @ subtopology of the deployment (DpManager, BufferManager, BufferAccumulator,
    @ DpWriter, DpCatalog), to which the ports below are connected.
    topology Subtopology {
        instance rpiCameraManager

        @ Requests a container; to DataProducts.Subtopology.productGetIn
        port productGetOut = rpiCameraManager.productGetOut

        @ Sends a filled container; to DataProducts.Subtopology.productSendIn
        port productSendOut = rpiCameraManager.productSendOut

        @ Returns the buffer of a container that is not sent; to the buffer manager
        @ the containers come from (DataProducts.dpBufferManager.bufferSendIn)
        port containerReturnOut = rpiCameraManager.containerReturnOut
    }
}
