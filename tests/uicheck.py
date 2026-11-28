"""
Every run of bare_app in the tests is measured (B-2's review 2):
BARE_APP_UI_CHECK=1 makes it log "ui-check: ..." for whatever breaks the
grid's rules (a row or a text cut, a list without its bar, a notification
or a hint cut, a footer's hint cut, a drawn text out of its place...);
verify() fails the run on any such line but those it says are expected
(allow: parts of the line, for a run that makes one on purpose).
"""
import re

ENV = {"BARE_APP_UI_CHECK": "1"}
LINE = re.compile(r"\] W ui-check: (.*)")


def unexpected(log, allow=()):
    return [p for p in LINE.findall(log) if not any(a in p for a in allow)]


def verify(name, log, failures, allow=()):
    """the ui-check lines of the run's log not allowed: each a failure"""
    bad = unexpected(log, allow)
    if bad:
        failures.append("%s: ui-check: %s" % (name, "; ".join(sorted(set(bad))[:5])))
        print("%-72s FAIL: ui-check: %s" % (name, sorted(set(bad))[0]), flush=True)
    return not bad
