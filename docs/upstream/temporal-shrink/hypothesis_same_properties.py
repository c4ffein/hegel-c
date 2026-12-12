"""The leap-day and datetime properties of temporal_shrink.c under
Hypothesis's own dates() and datetimes(), one run per seed.

    uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py leap
    uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py pair
"""

import datetime as dt
import sys

import hypothesis
from hypothesis import HealthCheck, Phase, given, seed, settings
from hypothesis import strategies as st


def run(name, strategy, fails, seeds=20, max_examples=20000):
    print(name)
    for s in range(seeds):
        last = []

        @seed(s)
        @settings(
            max_examples=max_examples,
            database=None,
            deadline=None,
            suppress_health_check=list(HealthCheck),
            report_multiple_bugs=False,
            phases=[Phase.generate, Phase.shrink],
        )
        @given(strategy)
        def test(value):
            if fails(value):
                last.append(value)
                raise AssertionError("fails")

        try:
            test()
            print(f"  seed {s:2}: no failure found")
        except AssertionError:
            print(f"  seed {s:2}: {last[-1].isoformat()}")


print("hypothesis", hypothesis.__version__)
if sys.argv[1] == "leap":
    run("dates(): fails on every 29 February", st.dates(), lambda d: d.month == 2 and d.day == 29)
else:
    run(
        "datetimes(): fails from 2038-01-19T03:14:08 on",
        st.datetimes(),
        lambda d: d >= dt.datetime(2038, 1, 19, 3, 14, 8),
    )
