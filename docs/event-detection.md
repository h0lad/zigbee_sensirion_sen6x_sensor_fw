# Portable indoor event detection experiment

The firmware implements multiscale detection with separate follow-up reporting.
See [reporting](reporting.md) for the deployed parameters. The Python experiment
below explores window selection and normalization independently of the radio.
Its score floor for the quantized test channel scales with window width. The
firmware uses a full resolution step and adds hysteresis, gap and retry handling.
The benchmark numbers describe the experiment only.

## Decision criteria

Evaluate detection delay and misses per signal shape, quiet triggers per hour,
and response to both higher and lower background noise after relocation.
Measure radio traffic separately. A poor result on weak events must remain
visible even when large events dominate. Neither an unlabelled day nor a
Zigbee state history gives ground truth for source identification.

## Method

Use a causal multiscale moving sum (MOSUM) contrast. A step produces a temporary
response even when the new level persists. A fixed reference can stay in alarm
indefinitely. CUSUM is attractive for small sustained changes but requires a
reference and reset policy. See [Meier, Kirch and Cho](https://www.jstatsoft.org/article/view/v097i08)
and [NIST on CUSUM](https://www.itl.nist.gov/div898/handbook/pmc/section3/pmc323.htm).
The online normalization, windows and trigger factor here are experimental
choices. Published significance levels do not apply.

1. Use fresh 1 Hz values. Take a trailing median of three. At each width
   (3, 30 and 180 seconds), subtract the previous window mean from the latest
   adjacent window mean. Keep the sign for interpretation.
2. Store the peak absolute contrast in each completed five-minute block per
   channel and width. Estimate typical variation by the median of the previous
   day's peaks. Limit this estimate to the recent seven-block median divided
   or multiplied by 1.15. This allows adaptation in either direction. A single
   unusual block cannot dominate a median. A long noisy activity can still
   contaminate the recent estimate. A quantized signal needs a scale floor.
3. Divide each absolute contrast by this scale and take the maximum across
   channels and widths. This permits a single strong gas response without
   requiring an unrelated humidity change. The maximum is a score, not a
   probability. More channels require recalibration.
4. Keep day one cyclic at 30 seconds. Do not trigger during learning. In the
   experiment, the first day supplies history only. No sample from the current
   block is used to set its own threshold.

## Reproduction and limits

Run from the repository root with Python 3 and NumPy.

    python3 tests/event_benchmark.py
    python3 tests/event_benchmark.py --validate

Development uses seeds 0–19. Validation uses seeds 100–119 with a level shift
and either half or twice the noise. Event amplitudes scale with noise to test
equal signal-to-noise ratios. The same event shapes occur during training.
These are five synthetic signals with correlated noise over time, no sensor
chemistry, no missing samples and no labelled household activities. The short
pulse is an input to the detector, not proof that gas reaches the sensor.
The first repeated event starts one hour after the move. Performance immediately
after the move is not established.

| Validation, factor 2.7 | Before / 120 | After / 120 | Quiet trigger groups |
| --- | ---: | ---: | ---: |
| 3 s only, daily history | 18 | 19 | 39 |
| 3 s only, local adaptation | 18 | 19 | 0 |
| Three widths, daily history | 98 | 88 | 436 |
| Three widths, local adaptation | 98 | 97 | 15 |

For the last row, short strong pulses scored 37/40, humidity ramps 40/40,
mixed pulses 40/40, dust pulses 38/40, slow ramps 40/40 and weak pulses 0/40.
Median delay among hits was 26 seconds. A hit means any trigger within the
injected interval. Coincident false triggers can inflate this count. Quiet
groups merge gaps up to 60 seconds and exclude injected intervals, their
360-second tails and the first hour after moving. The median last trigger in
that hour occurred at 351 seconds. The groups are neither radio packets nor
confirmed false alarms in a home. These comparisons isolate window selection
and adaptation, not the current C firmware versus the prototype.

## Field validation and future work

- Verify the 30-minute heartbeat and snapshot delivery under packet loss.
  Measure stack headroom and burst rates on the device.
- Retain relative peak, duration, rise, decay, integrated excess and the
  contributing channels. Compare water vapour content alongside temperature
  to distinguish heating from adding moisture. Group correlated particle bands.
  Preserve separate absolute air quality warnings. A steady high level should
  not become safe just because the contrast returned to zero.
- For an explicit move, restart learning. An unannounced move and a persistent
  source can have identical observations. Adapt the noise profile continuously
  but never silently declare a move or suppress a new event for a day.
- Learn recurring patterns from confirmed examples and allow unknown sources.
  A VOC change alone cannot identify a toilet visit, flatulence or cleaning.
  The [Sensirion VOC Index](https://sensirion.com/media/documents/02232963/6294E043/Info_Note_VOC_Index.pdf)
  already adapts to recent exposure. Do not infer gas identity from its level.
- Replay real timestamped 1 Hz samples with independent event annotations
  through both detectors. Hold out entire rooms and days. Include weak pulses,
  ventilation, mixed activities, idle periods and moves without power loss.
  Measure the same physical source at different distances as well as equal
  signal-to-noise cases. Freeze parameters before evaluating held-out rooms.
