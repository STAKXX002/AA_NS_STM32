"""Homing and 3-stage paired motion through the real firmware in Renode."""
import pytest

from harness import T_MOVE, T_HOME


@pytest.mark.slow
def test_full_3stage_paired_cycle(sim):
  """End-to-end test: Stage 0 initialization, Stage 1 paired motion,
  Stage 2 paired motion, and Return to Stage 0."""
  # 1. Stage 0 initialization (all axes to MAX)
  sim.home_stage0()
  sim.uart('POS')
  sim.expect('STAGE 0')
  sim.expect('A1 READY POS 40.000')
  sim.expect('A2 READY POS 40.000')
  sim.expect('A3 READY POS 40.000')
  sim.expect('A4 READY POS 40.000')

  # 2. Stage 1: Pair 1 (A1 & A3) move together to MIN (0.000)
  sim.uart('STAGE 1')
  sim.expect('STAGE 1 START')
  sim.expect('STAGE 1 READY', timeout=T_MOVE)
  sim.uart('POS')
  sim.expect('STAGE 1')
  sim.expect('A1 READY POS 0.000')
  sim.expect('A2 READY POS 40.000')
  sim.expect('A3 READY POS 0.000')
  sim.expect('A4 READY POS 40.000')

  # 3. Stage 2: Pair 2 (A2 & A4) move together to MIN (0.000)
  sim.uart('STAGE 2')
  sim.expect('STAGE 2 START')
  sim.expect('STAGE 2 READY', timeout=T_MOVE)
  sim.uart('POS')
  sim.expect('STAGE 2')
  sim.expect('A1 READY POS 0.000')
  sim.expect('A2 READY POS 0.000')
  sim.expect('A3 READY POS 0.000')
  sim.expect('A4 READY POS 0.000')

  # 4. Return to Stage 0: all axes return together to MAX (40.000)
  sim.uart('STAGE 0')
  sim.expect('STAGE 0 START')
  sim.expect('STAGE 0 READY', timeout=T_MOVE)
  sim.uart('POS')
  sim.expect('STAGE 0')
  sim.expect('A1 READY POS 40.000')
  sim.expect('A2 READY POS 40.000')
  sim.expect('A3 READY POS 40.000')
  sim.expect('A4 READY POS 40.000')


@pytest.mark.slow
def test_no_intermediate_stops(sim):
  """Verify that intermediate stops and non-stage moves are rejected."""
  sim.home_stage0()
  sim.uart('MOVE 1 5')
  sim.expect('NO INTERMEDIATE STOPS')
  sim.uart('STAGE 1.5')
  sim.expect('INVALID')


@pytest.mark.slow
def test_unexpected_switch_hit_is_a_fault(sim):
  """Verify that tripping an unexpected switch during stage motion faults."""
  sim.home_stage0()
  sim.uart('STAGE 1')
  sim.expect('STAGE 1 START')
  sim.press((1, 'max'))
  sim.expect('FAULT: A1 SWITCH ACTIVE', timeout=T_MOVE)
