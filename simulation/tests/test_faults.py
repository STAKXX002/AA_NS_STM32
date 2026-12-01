"""Fault policy: while faulted only RST, OFF, STOP and queries are accepted."""


def test_switch_conflict_latches_fault(sim):
  sim.rx = ''
  sim.press((1, 'min'), (1, 'max'))
  sim.expect('FAULT: A1 SWITCH CONFLICT')


def test_on_rejected_while_faulted(faulted):
  faulted.uart('ON')
  faulted.expect('FAULT - RST REQUIRED')


def test_off_allowed_while_faulted(faulted):
  faulted.uart('OFF')
  faulted.expect('LIGHT OFF')


def test_stop_allowed_while_faulted(faulted):
  faulted.uart('STOP')
  faulted.expect('HATCH STOPPED')


def test_motion_and_hatch_blocked_while_faulted(faulted):
  faulted.uart('NEXT')
  faulted.expect('FAULT - RST REQUIRED')
  faulted.uart('ZERO')
  faulted.expect('FAULT - RST REQUIRED')
  faulted.uart('OPEN')
  faulted.expect('FAULT - RST REQUIRED')


def test_rst_clears_fault(faulted):
  faulted.uart('RST')
  faulted.expect('RST')
  faulted.expect('STAGE UNKNOWN')
  assert 'HOME REQUIRED' not in faulted.rx
  faulted.uart('ON')
  faulted.expect('LIGHT ON')
