#pragma once

#include "rt/bytes.h"
#include "rt/result.h"

namespace net
{

// A bidirectional byte stream (socket, TLS session, ...). Blocking.
struct Stream
{
    virtual ~Stream ();

    // Sends every byte or fails.
    virtual rt::Status SendAll (const void * data, usize size) = 0;
    // Receives at least one byte; 0 means the peer closed the stream.
    virtual rt::Result<usize> RecvSome (void * data, usize size) = 0;

    // Receives exactly size bytes; a close before that is an error.
    rt::Status RecvAll (void * data, usize size);
};

}        // namespace net
