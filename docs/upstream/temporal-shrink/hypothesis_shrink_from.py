"""Where Hypothesis's shrinker ends when the first failing date is a given
leap day, for a test failing on every 29 February, when a date is one
integer: the day offset, shrinking toward 2000-01-01 (libhegel's encoding,
and that of dates() before Hypothesis 5.8.1). Uses Hypothesis's engine,
which is internal API: written against Hypothesis 6.170.40.

    uv run --no-project --with hypothesis==6.170.40 python hypothesis_shrink_from.py
"""

import datetime as dt
from random import Random

import hypothesis
from hypothesis import HealthCheck, settings
from hypothesis.internal.conjecture.engine import ConjectureRunner
from hypothesis.internal.escalation import InterestingOrigin

MIN = dt.date(1, 1, 1)
MAX = dt.date(9999, 12, 31)
APART = (MAX - MIN).days
CENTER = (dt.date(2000, 1, 1) - MIN).days
ORIGIN = InterestingOrigin(AssertionError, "leap day", 1, (), ())


def shrink_from(start):
    def test(data):
        day = MIN + dt.timedelta(days=data.draw_integer(0, APART, shrink_towards=CENTER))
        if day.month == 2 and day.day == 29:
            data.mark_interesting(ORIGIN)

    runner = ConjectureRunner(
        test,
        settings=settings(database=None, max_examples=1, suppress_health_check=list(HealthCheck)),
        random=Random(0),
    )
    runner.cached_test_function([(start - MIN).days])
    runner.shrink_interesting_test_cases()
    (final,) = runner.interesting_test_cases.values()
    return MIN + dt.timedelta(days=final.choices[0])


print("hypothesis", hypothesis.__version__)
for year in [4, 1996, 2004, 2024, 2096, 2104, 2400, 9996]:
    start = dt.date(year, 2, 29)
    print(f"  from {start.isoformat()}: shrinks to {shrink_from(start).isoformat()}")
