# Reporting algorithm

The first 24 hours use cyclic measurement reporting only. There is no event
trigger during this phase. After training, the default adaptive heartbeat is
1800 seconds, and significant changes in either direction can report sooner.
Cooking, showering and vacuuming are examples of events to report, rather than
activities to classify or exclude from reporting.

## Why this design

A single day of unlabelled observations is insufficient to learn a reliable
recurring daily activity model. Training therefore estimates background
variability rather than treating every observed level as normal. A portable
sensor also needs thresholds relative to its present environment.

The [multiscale MOSUM detector](event-detection.md) learns typical changes
across adjacent windows. A separate robust dispersion estimate and EWMA
control follow-up reports during a change. This is a practical embedded design, not a claim of optimal
accuracy on real household data. Its thresholds require evaluation on real
sensor traces if a particular false-alarm rate or detection guarantee is needed.

| Method considered | Decision |
| --- | --- |
| Mean / standard deviation of daily levels | A shower or cooking period can broaden the estimated background substantially. Use local, robust dispersion instead. |
| Median absolute deviation (MAD) | Selected for robustness and small, bounded memory. Used hierarchically to limit the influence of occasional activity periods. |
| Shewhart-style immediate threshold | Selected for large changes, after a median of three fresh samples rejects an isolated spike. |
| EWMA | Selected for smaller persistent changes. Smoothing needs one float per channel and reacts to gradual movement. |
| CUSUM | A useful alternative for small mean shifts, but it introduces cumulative evidence and reset parameters. MOSUM tracks a moving reference without accumulating deviations indefinitely. |

MAD and its normal-distribution scale factor are described by
[NIST](https://www.itl.nist.gov/div898/software/dataplot/refman2/auxillar/mad.htm)
and [Rousseeuw and Croux (1993)](https://www.tandfonline.com/doi/abs/10.1080/01621459.1993.10476408).
The robustness argument for Hampel-style outlier identification appears in
[Davies and Gather (1993)](https://www.tandfonline.com/doi/abs/10.1080/01621459.1993.10476339).
[NIST's EWMA description](https://www.itl.nist.gov/div898/handbook/pmc/section3/pmc314.htm)
explains the usefulness of smoothing for gradual changes; its
[CUSUM comparison](https://www.itl.nist.gov/div898/handbook/pmc/section3/pmc323.htm)
describes the alternative considered here. The specific hybrid, multipliers
and adaptation rules below are engineering choices, not results from those
papers or textbook control-chart false-alarm guarantees.

## Learning and relative noise

Fresh readings arrive at approximately 1 Hz. Only fresh observation intervals
of at most two seconds advance the 86400-second learning clock. Cached readings,
long outages and cleaning pauses do not substitute for observation time.
Restarting, replacing the sensor or changing adaptive mode clears the profile.

For each channel:

1. Collect up to 60 raw observations per minute. At least 45 observations and
   a fresh boundary sample are required for a usable minute.
2. Compute `sigma = 1.4826 * median(abs(x - median(x)))`. Unlike the old
   first-difference estimator, this does not divide by `sqrt(2)` and assume
   independent neighbouring readings.
3. For concentration/index channels, store `sigma / max(abs(median(x)), m/r)`.
   Here `m` is the minimum useful reporting change and `r` is the relative
   reporting fraction. The denominator floor handles zeros and sparse particle
   counts. Temperature and humidity currently use absolute dispersion;
   ratios of Celsius readings would depend on the arbitrary Celsius zero.
4. Store the median of those estimates in each half-hour bucket, requiring
   at least 15 usable minutes. Keep a ring of 48 buckets; missing buckets are
   invalid, rather than zero-noise data. Use the current provisional bucket
   while building the profile.
5. The median of available bucket estimates provides the long-term prior.
   Estimates continue updating after training. This limits the influence of
   occasional showers/cooking on the daily profile; it does not guarantee
   rejection if activity dominates most of the observations.

To handle relocation, also retain the most recent five usable minute estimates.
Once at least three are available, use their median whenever it differs from
the daily prior by more than a factor of two. This adapts both upward and
downward in roughly three to five measured minutes under continuous sampling.
A lone disturbed minute cannot dominate an established five-minute window.
There is no new learning phase when the location changes, and the level change
itself can trigger a report. A relocation and a real activity event cannot be
reliably distinguished from these sensor values alone.

## Event detection and follow-up reports

For each channel, compare adjacent means over 3, 30 and 180 fresh filtered
samples at nominally 1 Hz. Each scale records its largest absolute difference
in each five-minute block with at least 225 valid contrasts. Use the median
of up to 288 completed blocks. When at least four of the last seven blocks
are usable, clamp this estimate between the recent median divided and
multiplied by 1.15. Gaps over two seconds and invalid data clear the windows.

The trigger is 2.7 times the larger of that estimate and one sensor resolution
step. Until a scale has usable history it uses the minimum change below.
Any scale can start a change. A channel settles after 15 consecutive filtered
observations below 60% of the trigger on all scales. A stable plateau can
therefore settle at a new level. This does not imply safe air quality.
The first active channel and the last channel to settle trigger snapshots of
all available channels. Zigbee sends them as individual attribute reports.

During an active change the following thresholds limit additional updates.
The reference level is the last successfully sent measurement, not an absolute
level learned in the original room. Concentration noise estimates are scaled
back into measurement units at this reference level. The threshold is
`max(m, r * abs(reference), 4.5 * sigma)`.

| Channel | Minimum useful change `m` | Relative fraction `r` |
| --- | --- | --- |
| Humidity | 2 percentage points | 0 |
| Temperature | 0.3 degrees Celsius | 0 |
| VOC / NOx index | 5 | 5% |
| CO2 | 30 ppm | 3% |
| Formaldehyde | 1 ppb | 5% |
| Particles 0.3-0.5 um | 0.5 particles/cm³ | 10% |
| Particles 0.5-1 um | 0.2 particles/cm³ | 10% |
| Other particle bands | 0.1 particles/cm³ | 10% |

A median of the last three fresh values provides the current level. A deviation
of at least three thresholds reports immediately once that median confirms it;
a clean step typically takes two changed observations, about one second after
onset at 1 Hz. This latency is additional to the sensor's physical response.

For smaller changes, smooth the median with EWMA `alpha = 0.2`. Both the current
median and EWMA must differ from the reference by at least one threshold.
This catches persistent changes and ramps while suppressing brief fluctuations.
A successful report reanchors the reference and EWMA. Neither path waits for
`report_interval`. A quiet channel reports at `report_max_interval`; each
successful event report restarts its heartbeat deadline.

Invalid/recovered data, manual publication and device state transitions retain
immediate status delivery in every mode. These are separate from activity
detection. Rejected sends retry with bounded exponential backoff; the reference
only changes when the Zigbee stack accepts a report request. This is not an
application-level delivery acknowledgement from the coordinator.

## Configuration and upgrade

`report_learning_period` remains available as a read-only diagnostic reporting
1440 minutes on updated firmware. The converter also displays the actual shorter
learning duration reported by older firmware, without offering a write control.
Its former write command and the old 5-120 minute algorithm are
removed. `report_interval` controls cyclic/learning reports only, and is
independent of the adaptive heartbeat. `report_max_interval` defaults to 1800
seconds and retains its supported 300-3600 second range.

Existing persistent heartbeat settings survive an update. Set
`report_max_interval` to `1800` explicitly if the device previously stored 3600.
Replace the converter, restart Zigbee2MQTT and reconfigure the device. Read-only
learning time must use the diagnostic expose category: Zigbee2MQTT rejects a
read-only expose marked `config` with `Config expose must be settable`.

The converter remains generic for SEN62, SEN63C, SEN65, SEN66, SEN68 and SEN69C.
The universal definition filters exposed measurements from the cached sensor
model and refreshes the UI when a new model is reported. It preserves the last
known capabilities during disconnects, and falls back to all fields before
detection. Reconfiguration skips unsupported channels. Custom cluster schemas
are refreshed before status/configuration reads and writes, including after
converter hot reload. This avoids stale-schema errors when reading newly added
attributes. These changes were also checked against the live Z2M 2.14.3 frontend
with zigbee-herdsman-converters 26.125.0. A model read refreshes the retained
device definition after loading the converter in this Z2M version.

## Verification

Host tests cover a complete learning day with shower/cooking/vacuum events,
cyclic-only reporting throughout training, the exact 24-hour transition,
relative concentration scaling, both directions of location/noise changes,
isolated spikes, event onset and recovery, sparse/invalid samples, clock wrap,
failed sends and randomized fault streams. The multi-channel simulation runs
two days so the first day trains and the second exercises adaptive detection.
These synthetic checks verify behaviour, not household activity classification
or a universal optimum.
