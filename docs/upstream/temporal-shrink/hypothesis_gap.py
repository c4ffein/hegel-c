"""The skipped-wall-time property of temporal_shrink.c (modes gap and
gap-wide) under Hypothesis's datetimes(), one run per seed.

    uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py year
    uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py wide
"""

import datetime as dt
import sys
from zoneinfo import ZoneInfo

import hypothesis
from hypothesis import HealthCheck, Phase, given, seed, settings
from hypothesis import strategies as st

NY = ZoneInfo("America/New_York")


def imaginary(d):
    there_and_back = d.astimezone(dt.timezone.utc).astimezone(NY)
    return there_and_back.replace(tzinfo=None) != d.replace(tzinfo=None)


print("hypothesis", hypothesis.__version__)
if sys.argv[1] == "year":
    strategy = st.datetimes(
        dt.datetime(2000, 1, 1),
        dt.datetime(2000, 12, 31, 23, 59, 59, 999999),
        timezones=st.just(NY),
    )
else:
    strategy = st.datetimes(timezones=st.just(NY))
for s in range(20):
    last = []

    @seed(s)
    @settings(
        max_examples=5000,
        database=None,
        deadline=None,
        suppress_health_check=list(HealthCheck),
        report_multiple_bugs=False,
        phases=[Phase.generate, Phase.shrink],
    )
    @given(strategy)
    def test(d):
        if imaginary(d):
            last.append(d)
            raise AssertionError("fails")

    try:
        test()
        print(f"  seed {s:2}: no failure found")
    except AssertionError:
        print(f"  seed {s:2}: {last[-1].replace(tzinfo=None).isoformat()}")
