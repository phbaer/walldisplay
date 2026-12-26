"""Letter index of a media folder, for the quick jump strip on the panel.

Home Assistant returns a folder in the player's own order without its sort
keys. Players sort albums by their first word, often without a leading article,
and people by surname ("Douglas Adams" is under A). The index therefore finds
the letters that fit the order best and is left out when the folder does not
look alphabetical. The blueprint contains the same rules; keep them aligned.
"""
from __future__ import annotations

import re

MIN_ITEMS = 20
MIN_FIT_PERCENT = 90
LABELS = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ…"
OTHER = len(LABELS) - 1
ARTICLES = ("THE", "EL", "LA", "LOS", "LAS", "LE", "LES")
# Characters that sort like the letter in the same position of LABELS.
_GROUPS = (
    "0123456789", "AÀÁÂÃÄÅĀĂĄÆ", "B", "CÇĆĈĊČ", "DĎĐÐ", "EÈÉÊËĒĔĖĘĚ", "F", "GĜĞĠĢ", "HĤĦ",
    "IÌÍÎÏĨĪĬĮİ", "JĴ", "KĶ", "LĹĻĽĿŁ", "M", "NÑŃŅŇ", "OÒÓÔÕÖØŌŎŐŒ", "P", "Q", "RŔŖŘ",
    "SŚŜŞŠȘ", "TŢŤŦȚÞ", "UÙÚÛÜŨŪŬŮŰŲ", "V", "WŴ", "X", "YÝŶŸ", "ZŹŻŽ",
)
_RANKS = {character: rank for rank, group in enumerate(_GROUPS) for character in group}
_WORD = re.compile(r"[^\W_][\w'’]*")


def _candidates(title: str, any_word: bool) -> list[int]:
    """Return the label positions a title may be sorted under."""
    words = _WORD.findall(title.upper())
    if not any_word:
        words = words[1:2] if len(words) > 1 and words[0] in ARTICLES else words[:1]
    return [_RANKS.get(word[0], OTHER) for word in words] or [0]


def letter_index(titles: list[str]) -> list[list[str | int]]:
    """Return [label, first position] pairs, or nothing for an unsorted folder.

    Finds the longest run of titles whose letters never go back, choosing one
    letter per title. `lengths` and `runs` describe the best run that ends at
    each letter; a run is stored as the start of every letter in it.
    """
    if len(titles) < MIN_ITEMS:
        return []
    for any_word in (False, True):
        lengths = [0] * len(LABELS)
        runs: list[list[list[str | int]]] = [[] for _ in LABELS]
        for position, title in enumerate(titles):
            before_lengths, before_runs = lengths[:], runs[:]
            for rank in _candidates(title, any_word):
                # Of equally long runs take the last letter: it starts earlier,
                # so a jump never skips a name.
                length, last = max((before_lengths[letter], letter) for letter in range(rank + 1))
                run = before_runs[last]
                lengths[rank] = length + 1
                runs[rank] = run if run and run[-1][0] == LABELS[rank] else [*run, [LABELS[rank], position]]
        longest = max(lengths)
        if longest * 100 >= MIN_FIT_PERCENT * len(titles):
            index = runs[lengths.index(longest)]
            return index if len(index) > 1 else []
    return []
