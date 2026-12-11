"""Switch-driven 3-stage sequence and supervision through real firmware in Renode."""
import time

import pytest

from harness import T_MOVE


def _assert_ordered(text, lines):
  pos = 0
  for line in lines:
    idx = text.find(line, pos)
    assert idx >= 0, f'missing {line!r} after offset {pos} in:\n{text}'
    pos = idx + len(line)


@pytest.mark.slow
def test_three_full_next_cycles(stage0):
  """S1: from stage 0, three full NEXT cycles over UART, assert all output lines and final stage 0."""
  for _ in range(3):
    out1 = stage0.run_next_phase(
        release_sw=((1, 'max'), (3, 'max')),
        press_sw=((1, 'min'), (3, 'min')),
        target_stage=1,
    )
    _assert_ordered(out1, ['STAGE 1 START', 'A1 MIN HIT', 'A3 MIN HIT', 'STAGE 1 READY'])

    out2 = stage0.run_next_phase(
        release_sw=((2, 'max'), (4, 'max')),
        press_sw=((2, 'min'), (4, 'min')),
        target_stage=2,
    )
    _assert_ordered(out2, ['STAGE 2 START', 'A2 MIN HIT', 'A4 MIN HIT', 'STAGE 2 READY'])

    out0 = stage0.run_next_phase(
        release_sw=((1, 'min'), (2, 'min'), (3, 'min'), (4, 'min')),
        press_sw=((1, 'max'), (2, 'max'), (3, 'max'), (4, 'max')),
        target_stage=0,
    )
    _assert_ordered(out0, [
        'STAGE 0 START',
        'A1 MAX HIT',
        'A2 MAX HIT',
        'A3 MAX HIT',
        'A4 MAX HIT',
        'STAGE 0 READY',
    ])

  stage0.uart('STAGE')
  stage0.expect('STAGE 0')


@pytest.mark.slow
def test_skew_within_limit(stage0):
  """S2: second axis of a pair hits later within PAIR_SKEW_TIMEOUT_MS, completes."""
  stage0.uart('NEXT')
  stage0.expect('STAGE 1 START')
  stage0.switch_after(0.2, release=((1, 'max'), (3, 'max')), press=((1, 'min'),))
  stage0.expect('A1 MIN HIT', timeout=10.0)
  stage0.switch_after(0.4, press=((3, 'min'),))
  stage0.expect('A3 MIN HIT', timeout=10.0)
  stage0.expect('STAGE 1 READY', timeout=10.0)


@pytest.mark.slow
def test_dead_switch_timeout(stage0):
  """S3: MIN switches never assert -> FAULT: A<n> TIMEOUT within RENODE_BUILD timeout."""
  stage0.uart('NEXT')
  stage0.expect('STAGE 1 START')
  stage0.switch_after(0.2, release=((1, 'max'), (3, 'max')))
  stage0.expect('FAULT: A1 TIMEOUT', timeout=T_MOVE)


def test_stop_mid_phase_then_zero(stage0):
  """S4: STOP mid-phase -> STAGE UNKNOWN, then ZERO recovers back to stage 0."""
  stage0.uart('NEXT')
  stage0.expect('STAGE 1 START')
  stage0.switch_after(0.2, release=((1, 'max'), (3, 'max')))
  stage0.uart('STOP')
  stage0.expect('HATCH STOPPED')
  stage0.uart('STAGE')
  stage0.expect('STAGE UNKNOWN')

  stage0.run_zero()
  stage0.uart('STAGE')
  stage0.expect('STAGE 0')


def test_machine_reset_mid_phase_then_zero(stage0):
  """S5: machine reset mid-phase -> banner STAGE UNKNOWN, no motion, ZERO recovers."""
  stage0.uart('NEXT')
  stage0.expect('STAGE 1 START')
  stage0.switch_after(0.2, release=((1, 'max'), (3, 'max')))

  # Reset the STM32 machine with switches left in transit (P13 released, P24 on MAX)
  stage0.reset(press=((2, 'max'), (4, 'max')))
  _assert_ordered(stage0.rx, ['READY', 'STAGE UNKNOWN', 'AA_BUILD:'])

  quiet = stage0.drain(0.4)
  assert 'START' not in quiet
  assert 'HIT' not in quiet
  assert 'FAULT' not in quiet

  stage0.uart('STAGE')
  stage0.expect('STAGE UNKNOWN')

  stage0.run_zero()
  stage0.uart('STAGE')
  stage0.expect('STAGE 0')


def test_build_command_returns_banner(sim):
  """S6: BUILD over UART returns the exact AA_BUILD banner line."""
  sim.drain(0.1)
  banner_lines = [line for line in sim.transcript.splitlines()
                  if line.startswith('AA_BUILD: ')]
  assert len(banner_lines) == 1, f'expected 1 AA_BUILD banner line in {sim.transcript!r}'
  sim.uart('BUILD')
  sim.expect(banner_lines[0])

