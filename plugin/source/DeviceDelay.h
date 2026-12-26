#pragma once

namespace rysum
{
/** the standalone's audio device: how late a key pressed to what one hears arrives in the sound that is computed then,
    in seconds - the way out to the loudspeaker (as the driver says) and the block a key waits for its turn.
    -1 where it is not known: in a host, which has the device. Message thread. */
double deviceDelaySeconds();
} // namespace rysum
