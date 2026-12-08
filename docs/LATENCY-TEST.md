# Latency test on the rig (#12)

Goal: know LiveRack's real round-trip latency for each audio driver and buffer
size, and check it against the figure in the guide (buffer + device I/O + rack
latency + Dante latency). Done with a transfer function measurement in REW or
Open Sound Meter (OSM) using a loopback reference.

Run it on the Ryzen setup you use for services, and again on the Mac if you
want the Mac's numbers. The test needs a quiet room only if a mic is used; this
one is electrical, so no mic is needed.

## What you need

- The computer running REW or OSM, with an interface that has an input and an
  output you can send through the console. A measurement of the interface on its
  own (output wired straight back to input) is the **reference**.
- A console channel patched so the signal goes: measurement output -> console
  input -> console output to LiveRack (Dante or SoundGrid) -> LiveRack rack ->
  back to the console -> console output -> measurement input. This is the
  setup from "Testing with the CL5" in the README.
- One empty rack in LiveRack (no plugins) on that channel, so the rack adds no
  latency of its own. Not in a latency group.

## Steps

1. **Reference.** Measure with the measurement output wired straight to its input
   (or through the console only, with LiveRack bypassed or not in the path). In
   REW use the loopback / timing reference option; in OSM use its reference
   channel. Write down the delay it shows. This removes the measurement
   interface's own delay.
2. **Through LiveRack.** Put LiveRack in the path as described above. Measure
   with the same level and a sweep or pink noise. Write down the delay (peak of
   the impulse response, or the time shown by the tool).
3. **Latency through LiveRack** = step 2 minus step 1 (the console and network
   are included in both only if the reference also goes through the console; say
   which you did).
4. Repeat steps 2 and 3 for each buffer size you use (e.g. 64, 128, 256). Change
   the buffer in LiveRack's audio driver settings (the driver, not the rack).
5. Add a rack with plugins you use (your usual master chain). Measure once more,
   and compare with the latency LiveRack shows on the strip. They should match
   the strip's figure plus the empty-rack figure.
6. If you use two drivers (e.g. Dante and ASIO/SoundGrid), repeat for each.

## What to send back

A short table, one row per measurement: computer, driver, buffer size, rack
(empty or plugins), reference delay, delay through LiveRack, and the latency the
strip shows. Screenshots of the measurement are optional.

## How we judge it

- Empty rack: round trip should be about two buffers plus the device and network
  figures. A large unexplained extra is a bug to file.
- With plugins: the extra should equal the latency the strip shows. A difference
  means a plugin reports its latency wrongly or LiveRack miscounts.
