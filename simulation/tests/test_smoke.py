"""Fast checks: boot, command parser, light, stage query, removed commands."""


def test_boot_banner(sim):
  assert 'READY' in sim.transcript
  assert 'STAGE UNKNOWN' in sim.transcript
  assert 'AA_BUILD:' in sim.transcript


def test_unknown_and_removed_commands(sim):
  for cmd in ('FOO', 'HOME ALL', 'HOME 1', 'CAL ALL', 'MOVE 1 5', 'HALT 1', 'STAGE 1'):
    sim.uart(cmd)
    sim.expect('UNKNOWN')


def test_light_on_off(sim):
  sim.uart('ON')
  sim.expect('LIGHT ON')
  sim.uart('OFF')
  sim.expect('LIGHT OFF')


def test_next_requires_known_stage(sim):
  sim.uart('NEXT')
  sim.expect('NO STAGE')


def test_stage_and_pos_report_switches(stage0):
  stage0.uart('STAGE')
  stage0.expect('STAGE 0')
  stage0.uart('POS')
  stage0.expect('STAGE 0')
  stage0.expect('A1 MAX')
  stage0.expect('A2 MAX')
  stage0.expect('A3 MAX')
  stage0.expect('A4 MAX')
