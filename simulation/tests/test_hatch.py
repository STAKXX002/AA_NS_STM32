"""Hatch actuator behaviour and interlocks."""
import pytest

from harness import T_HATCH


def test_second_open_is_busy(sim):
  sim.uart('OPEN')
  sim.expect('OPENING')
  sim.uart('OPEN')
  sim.expect('BUSY')
  sim.uart('STOP')
  sim.expect('HATCH STOPPED')


def test_close_while_opening_is_busy(sim):
  sim.uart('OPEN')
  sim.expect('OPENING')
  sim.uart('CLOSE')
  sim.expect('BUSY')


def test_hatch_blocked_while_an_axis_is_moving(stage0):
  stage0.uart('NEXT')
  stage0.expect('STAGE 1 START')
  stage0.switch_after(0.2, release=((1, 'max'), (3, 'max')))
  stage0.uart('OPEN')
  stage0.expect('BUSY')
  stage0.uart('STOP')
  stage0.expect('HATCH STOPPED')


@pytest.mark.slow
def test_open_then_close(sim):
  sim.uart('OPEN')
  sim.expect('OPENED', timeout=T_HATCH)
  sim.uart('CLOSE')
  sim.expect('CLOSED', timeout=T_HATCH)
