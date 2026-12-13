# The AI on the real joint: every run

The [README](../README.md#the-ai-on-the-real-joint-qnx-80) gives the result that counts: the second servo, held back by hand. This page keeps the rest of the real-joint history: the other runs with a hand, the ten-minute runs with no hand on both servos, the first servo before and after it started hunting, and the run that is kept but not used. Method: [`scripts/target/detect-trials.sh`](../scripts/target/detect-trials.sh), read by [`tools/detect_trials.py`](../tools/detect_trials.py); every number below is checked against its file by [`tools/claims.py`](../tools/claims.py).

<p align="center"><img src="media/hand-pen.gif" alt="" width="720"><br><sub>A pen stops the arm. The AI raises the alarm and asks the loop to hold, and the loop takes it (second servo, from the demo video). <a href="../results/detect-qnx-real-20261212-171711.log">run</a></sub></p>

The joint has had two servos: on Dec 11 the first started hunting around its holds (below) and was swapped for the second, recalibrated after it was fitted; the README's numbers are from the second.

Two other runs with the second servo and a hand are kept: in [`detect-qnx-real-20261211-223104.log`](../results/detect-qnx-real-20261211-223104.log) the obstacle sat too far along the arm's path, so in 9 trials the arm reached 130 degrees or more and the recording shows no onset (the advisor caught the 1 trial it shows); [`detect-qnx-real-20261211-223850.log`](../results/detect-qnx-real-20261211-223850.log) is a single trial to check where the obstacle sat (caught, 1 of 1).

**Ten minutes with no hand.** The same holds and ramps, 12 rounds:

| Run | Servo | Clean phase | False alarms |
|---|---|---:|---|
| [`detect-qnx-real-20261211-173507.log`](../results/detect-qnx-real-20261211-173507.log) | first, hunting | 600 s | 12 (11 `obstruction`, 1 `power_lost`) |
| [`detect-qnx-real-20261211-185047.log`](../results/detect-qnx-real-20261211-185047.log) | second, horn first fitted | 600 s | 2 (`power_lost`) |
| [`detect-qnx-real-20261211-205024.log`](../results/detect-qnx-real-20261211-205024.log) | second, horn re-seated and recalibrated (the README's trials) | 599 s | 1 (`power_lost`) |

- The first servo was hunting: holding still at 90 degrees it drew 358 mA (90th percentile), where it drew 8 mA on Dec 10 ([`detect-qnx-real-20261210-230409.log`](../results/detect-qnx-real-20261210-230409.log)), and the advisor flagged that current as an obstruction. The cause is not established: the second servo started hunting the same way after its hand trials, and the first held 90 degrees steadily again after resting for hours (checked on the bench, not recorded), which points to heat from long holds more than wear. The second servo draws 8 mA there.
- `power_lost` is raised when the joint should be working (moving, or 3 degrees or more from its reference) but draws under 15 mA. The second servo's 3 came on slow moves between 41.5 and 57.9 degrees, at 9.8 to 14.3 mA. They are reported as they are; the threshold has not been changed to hide them.

**Held back by hand, first servo** (Dec 11 00:37, before it started hunting, with its own calibration; [`results/detect-qnx-real-20261211-003737.log`](../results/detect-qnx-real-20261211-003737.log)):

- No hand: 0 false alarms in 101 s.
- With a hand: in all 10 of 10 trials the advisor raised `obstruction` and sent `HOLD`, and loopd took it. Each time the loop's target became where the arm was, 63.5 to 80.5 degrees, instead of 140.
- With the onset threshold at the clean phase's worst lag (4.9 degrees) for 20 ms, the recording shows that onset in 9 trials; the advisor caught 9 of 9, 17 to 134 ms after that onset (median 94 ms).
- In trial 4 the recording shows no onset, so it is not counted. The angle reading runs high while the servo draws current, which can hide the lag: the motor and the pot share the servo's ground wire. Measuring the pot against the servo's own ground on the breadboard halved that, but the angle still reads 4.9 degrees high at 400 mA and more (median, clean phase, [`results/detect-qnx-real-20261210-230409.log`](../results/detect-qnx-real-20261210-230409.log)); the rest is inside the servo's cable.
- loopd refused none of the advisor's advice in this run.

An earlier run, [`detect-qnx-real-20261211-002242.log`](../results/detect-qnx-real-20261211-002242.log), is kept but not used: a second copy of the advisor, left running by its calibration script, was also sending advice to loopd (fixed in [`advisor-demo.sh`](../scripts/target/advisor-demo.sh)).
