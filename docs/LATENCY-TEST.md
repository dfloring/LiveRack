# Latency test on the rig (#12)

Goal: measure how much delay LiveRack adds for each audio driver and buffer
size, and check it against the guide's formula: buffer + device I/O + rack
latency + Dante latency. The measurement is a transfer function in REW or Open
Sound Meter (OSM) with a loopback reference.

The expected figure in the guide is a formula, not a measured number. Whether
it is right is exactly what this test finds out.

## Before you start (do this well before a service)

- Use a spare console channel and a spare rack, not the channels of a live show.
- Write down the Dante Controller routes and the CL5 patch you are about to
  change, or save the CL5 scene and the Dante preset, so you can put everything
  back afterwards. Check it is back before the next service.
- No mic is needed; this test is electrical.

## What you need

- A computer running REW or OSM, with an audio interface that has an input and
  an output.
- The signal path from the "Testing with the CL5" section of the README:
  measurement output -> console input -> console output to LiveRack (Dante,
  SoundGrid or ASIO) -> an empty rack -> back to the console -> console output ->
  measurement input.
- One empty rack in LiveRack (no plugins) on that spare channel, not in a
  latency group, so the rack adds no delay of its own.

## Steps

1. **Reference (interface only).** Wire the interface's output straight to its
   own input and measure with the tool's loopback timing reference (in REW the
   timing reference option; in OSM its reference channel). Write down the delay.
   This is the measurement interface's own delay and is removed from the later
   results.
2. **Through the console and LiveRack.** Put the path above in place and measure
   with the same level and a sweep or pink noise. Write down the delay (the
   impulse response peak, or the time the tool shows).
3. **Result for this setup** = step 2 minus step 1. That is console + network +
   LiveRack together.
4. **Optional, to separate LiveRack from the console and network:** also measure
   the same path with LiveRack bypassed or the channel patched around it (console
   and network only), and subtract. Mark that row as optional in your table.
5. Repeat steps 2 and 3 for each buffer size you use (for example 64, 128, 256).
   The buffer is chosen in Devices > the driver's Settings.
6. Add the plugins you use in a real rack (your usual master chain) on the same
   channel and measure once more. The added delay (plugins rack minus empty rack)
   should equal the latency the rack's strip shows, in ms.
7. If you use more than one driver (for example Dante and ASIO), repeat for each.

## What to send back

A short table, one row per measurement: computer, driver, buffer size, rack
(empty or plugins), reference delay, delay through the setup, and the latency
the strip shows. Screenshots of the measurement are optional.

## How we judge it

- Compare the empty-rack result with the guide's formula for that buffer size.
  A large difference means the formula in the guide is wrong or LiveRack has an
  extra delay; either way it becomes an issue with your numbers attached.
- With plugins: the added delay should equal the strip's figure. A difference
  means a plugin reports its latency wrongly or LiveRack miscounts.
