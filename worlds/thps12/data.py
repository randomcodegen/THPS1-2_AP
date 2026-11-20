import json
from copy import deepcopy
from functools import lru_cache
from hashlib import sha256
from pkgutil import get_data
from .logic import STAT_NAMES, apply_logic, load_json, compile_rule
from .commerce import (
    CATALOG as COMMERCE_CATALOG,
    BY_ID,
    CASH,
    CHALLENGES,
    SHOP,
    COSMETICS,
    select_challenges,
)
from .challenge_logic import validate as validate_challenge_logic

CATALOG = json.loads(get_data(__package__, "career_catalog.json"))
SKATERS = json.loads(get_data(__package__, "skaters.json"))
SKATER_BY_NAME = {skater["name"]: skater for skater in SKATERS}
SKATER_STATS = json.loads(get_data(__package__, "skater_stats.json"))
RANDOMIZED_STAT_SKATERS = frozenset({"createaskater", "secretskater1", "secretskater2"})
if set(SKATER_STATS) != {skater["key"] for skater in SKATERS} or any(
    not isinstance(stats, dict)
    or set(stats) != set(STAT_NAMES)
    or any(type(value) is not int or not 1 <= value <= 10 for value in stats.values())
    or sum(stats.values()) < 50
    for stats in SKATER_STATS.values()
):
    raise ValueError("Invalid starting skater stats")
GAME = CATALOG["game"]
SLOT_PROTOCOL = 17
TRICKS = {name: 30_120_050 + i for i, name in enumerate(CATALOG["tricks"])}
LEVELS = CATALOG["levels"]
LEVEL_NAMES = {level["key"]: level["name"] for level in LEVELS}
GAPS = CATALOG["gaps"]
STAT_POINTS = CATALOG["stat_points"]
VV_SYMBOLS = CATALOG["vv_symbols"]
MISSION_REQUIREMENTS = json.loads(get_data(__package__, "mission_requirements.json"))
SHOP_ACCESS = "Progressive Shop Access"
ITEM_IDS = {
    **TRICKS,
    **{f'{level["name"]} Access': level["id"] for level in LEVELS},
    "Stat Point": 30120060,
    "Score Bonus": 30120061,
    "+1 Second": 30120062,
    SHOP_ACCESS: 30120063,
}
FILLER_ITEMS = ("Score Bonus", "+1 Second")
COSMETIC_IDS = {row["name"]: row["id"] for row in COSMETICS}
ITEM_IDS.update(COSMETIC_IDS)
CASH_IDS = {row["name"]: row["id"] for row in CASH.values()}
ITEM_IDS.update(CASH_IDS)
MISSIONS = {}
for level in LEVELS:
    for mission in level["missions"]:
        mission["requires"] = MISSION_REQUIREMENTS.get(
            mission["asset"].rsplit(".", 1)[-1], mission["requires"]
        )
        name = f'{level["name"]} - {mission["name"]}'
        ITEM_IDS[f"Unlock {name}"] = mission["id"]
        MISSIONS[name] = mission["id"]
LOCATIONS = {
    **MISSIONS,
    **{f'{LEVEL_NAMES[gap["level"]]} - Gap: {gap["name"]}': gap["id"] for gap in GAPS},
    **{
        f'{LEVEL_NAMES[point["level"]]} - {point["name"]}': point["id"]
        for point in STAT_POINTS
    },
    **{
        f'{LEVEL_NAMES[symbol["level"]]} - {symbol["name"]}': symbol["id"]
        for symbol in VV_SYMBOLS
    },
}

LOGIC_DOCUMENT = load_json(
    get_data(__package__, "location_logic.json").decode("utf-8-sig")
)
LOCATIONS.update({row["name"]: row["id"] for row in CHALLENGES if row["visible"]})
LOCATIONS.update({row["name"]: row["id"] for row in SHOP})
CATALOG = apply_logic(CATALOG, LOGIC_DOCUMENT, set(ITEM_IDS))
LEVELS, GAPS, STAT_POINTS, VV_SYMBOLS = (
    CATALOG[key] for key in ("levels", "gaps", "stat_points", "vv_symbols")
)
CHALLENGE_LOGIC_DOCUMENT = load_json(
    get_data(__package__, "challenge_logic.json").decode("utf-8-sig")
)
CHALLENGE_RULES = validate_challenge_logic(
    CHALLENGE_LOGIC_DOCUMENT,
    COMMERCE_CATALOG,
    set(ITEM_IDS) - set(COSMETIC_IDS) - set(FILLER_ITEMS),
    compile_rule,
)


def requirements(groups, selected_skater=None):
    if not isinstance(groups, list) or not 1 <= len(groups) <= 64:
        raise ValueError("Expected 1..64 requirement alternatives")
    compiled = []
    for group in groups:
        if not isinstance(group, list) or len(group) > 256:
            raise ValueError("Expected a bounded requirement group")
        entries = []
        targets = {}
        for value in group:
            if isinstance(value, str):
                item, count = value, 1
            elif isinstance(value, dict) and set(value) == {"item", "count"}:
                item, count = value["item"], value["count"]
            elif isinstance(value, dict) and set(value) == {"stat", "value"}:
                stat, target = value["stat"], value["value"]
                if (
                    not isinstance(stat, str)
                    or stat not in STAT_NAMES
                    or type(target) is not int
                    or not 0 <= target <= 10
                ):
                    raise ValueError("Invalid stat target")
                targets[stat] = max(targets.get(stat, 0), target)
                continue
            else:
                raise ValueError("Invalid counted item requirement")
            if (
                not isinstance(item, str)
                or item not in ITEM_IDS
                or type(count) is not int
                or not 1 <= count <= 50
            ):
                raise ValueError("Unknown item or invalid requirement count")
            entries.append((item, count))
        if targets:
            if not selected_skater or selected_skater.get("key") not in SKATER_STATS:
                raise ValueError("Stat targets require a selected skater")
            key = selected_skater["key"]
            base = SKATER_STATS[
                "createaskater" if key in RANDOMIZED_STAT_SKATERS else key
            ]
            if "starting_stats" in selected_skater:
                base = dict(
                    zip(STAT_NAMES, selected_skater["starting_stats"], strict=True)
                )
            # starting values are min
            # upgrades share one earned-point pool
            budget = sum(
                max(0, target - base[stat]) for stat, target in targets.items()
            )
            budget = max(
                [budget] + [count for item, count in entries if item == "Stat Point"]
            )
            entries = [(item, count) for item, count in entries if item != "Stat Point"]
            if budget:
                entries.append(("Stat Point", budget))
        compiled.append(entries)
    return compiled


def encode_groups(groups):
    return [
        [
            ITEM_IDS[item] if count == 1 else {"item": ITEM_IDS[item], "count": count}
            for item, count in group
        ]
        for group in groups
    ]


def encode_requirements(groups, selected_skater=None):
    return encode_groups(requirements(groups, selected_skater))


def career_sources(symbols, skater):
    return {
        **{
            row["id"]: dict(row, level=level["key"], kind="mission")
            for level in LEVELS
            for row in level["missions"]
        },
        **{row["id"]: dict(row, kind="gap") for row in GAPS},
        **{row["id"]: dict(row, kind="vv_symbol") for row in symbols},
        **{
            row["id"]: dict(
                row, kind="stat_point", requires=row["layout_requires"][skater["style"]]
            )
            for row in STAT_POINTS
        },
    }


_BASE_CAREER = {
    style: deepcopy(career_sources(VV_SYMBOLS, {"style": style}))
    for style in ("street", "park", "vert")
}
LOCATION_METADATA = {
    id_: (row["level"], row["kind"], row["key"])
    for id_, row in _BASE_CAREER["street"].items()
}
LOCATION_METADATA.update(
    (row["id"], ("menu", kind, str(row["id"])))
    for kind, rows in (("shop", SHOP), ("challenge", CHALLENGES))
    for row in rows
)
_BASE_CHALLENGES = deepcopy(CHALLENGE_RULES)
_SKATERS_BY_KEY = {row["key"]: row for row in SKATERS}
LOGIC_REVISION = sha256(
    b"".join(
        sha256(get_data(__package__, file).replace(b"\r\n", b"\n")).digest()
        for file in (
            "career_catalog.json",
            "commerce_catalog.json",
            "skaters.json",
            "skater_stats.json",
            "mission_requirements.json",
            "location_logic.json",
            "challenge_logic.json",
            "data.py",
            "logic.py",
            "challenge_logic.py",
            "commerce.py",
        )
    )
).hexdigest()


@lru_cache(maxsize=None)
def bundled_rules(skater_key):
    skater = _SKATERS_BY_KEY[skater_key]
    career = _BASE_CAREER[skater["style"]]
    _, nodes, sources = select_challenges(
        skater,
        {level["key"]: level["name"] for level in LEVELS},
        career,
        lambda row: requirements(row["requires"], skater),
        _BASE_CHALLENGES,
        shop_categories={row["purchase_category"] for row in SHOP},
        shop_budget=sum(row["price"] for row in SHOP),
    )
    return {
        "locations": {
            id_: encode_requirements(row["requires"], skater)
            for id_, row in career.items()
        },
        "challenge_rules": {
            id_: encode_groups(row["requires"]) for id_, row in nodes.items()
        },
        "challenge_sources": {
            id_: encode_groups(row["requires"]) for id_, row in sources.items()
        },
    }


def manifest(
    gaps,
    stat_points,
    vv_symbols,
    selected_skater,
    *,
    missions,
    active_levels,
    victory,
    commerce,
    challenge_rules,
    challenge_sources,
    shop_stages,
    fixed_stat_locations,
):
    selected_ids = {mission["id"] for mission in missions}
    shop_cash = any(row["kind"] == "shop" for row in commerce)
    baseline = bundled_rules(selected_skater["key"])
    locations = []
    career = (
        [
            mission
            for level in active_levels
            for mission in level["missions"]
            if mission["id"] in selected_ids
        ]
        + gaps
        + stat_points
        + vv_symbols
    )
    for row in career:
        id_ = row["id"]
        rule = encode_requirements(row["requires"], selected_skater)
        locations.append(
            id_ if rule == baseline["locations"][id_] else {"id": id_, "requires": rule}
        )
    for row in commerce:
        id_ = row["id"]
        if row["kind"] == "shop" and row["shop_stage"] > 1:
            locations.append({"id": id_, "shop_stage": row["shop_stage"]})
        else:
            locations.append(id_)
    challenge_overrides = {}
    for id_, node in challenge_rules.items():
        model = BY_ID[id_]
        changes = {
            field: node[field]
            for field in ("sources", "children")
            if node[field] != model[f"native_{field}"]
        }
        rule = encode_groups(node["requires"])
        if rule != baseline["challenge_rules"].get(id_):
            changes["requires"] = rule
        if changes:
            challenge_overrides[str(id_)] = changes
    source_overrides = {}
    for id_, source in challenge_sources.items():
        rule = encode_groups(source["requires"])
        if rule != baseline["challenge_sources"].get(id_):
            source_overrides[str(id_)] = rule
    data = {
        "protocol": SLOT_PROTOCOL,
        "logic_revision": LOGIC_REVISION,
        "shop_stages": shop_stages,
        "fixed_stat_locations": sorted(fixed_stat_locations),
        "challenge_rule_overrides": challenge_overrides,
        "challenge_source_overrides": source_overrides,
        "victory": victory,
        "active_levels": sorted(level["key"] for level in active_levels),
        "selected_skater": {
            key: selected_skater[key]
            for key in (
                "key",
                "name",
                "tag",
                "style",
                "starting_stats",
                "starter_pieces",
                "starter_rewards",
            )
            if key in selected_skater
        },
        "item_ids": [
            id_
            for name, id_ in ITEM_IDS.items()
            if name not in COSMETIC_IDS
            and (shop_cash or name not in CASH_IDS)
            and (shop_stages > 1 or name != SHOP_ACCESS)
        ],
        "locations": locations,
    }
    return data
