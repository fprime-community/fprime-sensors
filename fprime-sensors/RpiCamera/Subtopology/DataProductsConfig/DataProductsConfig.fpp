# Configuration of the standard Svc DataProducts subtopology for a deployment with an
# RpiCamera. It is a copy of Svc/Subtopologies/DataProducts/DataProductsConfig/DataProductsConfig.fpp
# of nasa/fprime at commit 83221ba with the BuffMgr constants changed. A configuration override replaces the
# whole file: compare it with that file when F Prime is updated.
module DataProductsConfig {
    #Base ID for the DataProducts Subtopology, all components are offsets from this base ID
    constant BASE_ID = 0x04000000

    module QueueSizes {
        constant dpCat    = 10
        constant dpMgr  = 10
        constant dpWriter   = 10
        constant dpBufferAccumulator = 10
        constant dpBufferManager   = 10
    }


    module StackSizes {
        constant dpCat    = 64 * 1024
        constant dpMgr  = 64 * 1024
        constant dpWriter   = 64 * 1024
        constant dpBufferAccumulator = 64 * 1024
        constant dpBufferManager   = 64 * 1024
    }

    module Priorities {
        constant dpCat    = 24
        constant dpMgr  = 23
        constant dpWriter   = 22
        constant dpBufferAccumulator = 21
        # dpBufferManager is passive; this value is kept for projects that use
        # the shared DataProducts config constants.
        constant dpBufferManager  = 21
    }

    module CpuAffinities {
        constant dpCat    = Os.TASK_DEFAULT
        constant dpMgr  = Os.TASK_DEFAULT
        constant dpWriter   = Os.TASK_DEFAULT
        constant dpBufferAccumulator = Os.TASK_DEFAULT
        # dpBufferManager is intentionally omitted because it is passive.
    }

    module BufferAccumulator {
        constant allocatorId   = 301
        constant maxNumBuffers = 10
    }

    # Buffer management constants
    module BuffMgr {
        # RpiCamera: the standard subtopology gives its buffer manager one bin, so every
        # buffer has the size of the largest image container. 8 MiB holds a JPEG of the
        # 4608 x 2592 pixels of a Camera Module 3 at the automatic IMAGE_SIZE_LIMIT
        # (width x height / 2 + 65536 = 6 037 504 bytes) and the container overhead.
        # Memory taken at start: dpBufferStoreSize x dpBufferStoreCount (32 MiB).
        constant dpBufferStoreSize  = 8 * 1024 * 1024
        constant dpBufferStoreCount = 4
        constant dpBufferManagerId  = 300
    }

    # Directory and file paths
    module Paths {
        constant dpDir    = "./DpCat"
        constant dpState  = "./DpCat/DpState.dat"
    }
}
