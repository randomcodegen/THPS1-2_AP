"""selection of challenges and cosmetic shop purchases"""

import json
from pkgutil import get_data
from .challenge_logic import blocked_trick_items, satisfied
from .logic import combine_alternatives

CATALOG = json.loads(get_data(__package__, "commerce_catalog.json"))
CHALLENGES = CATALOG["challenges"]
CHALLENGE_CATEGORIES = json.loads(get_data(__package__, "challenge_categories.json"))
SHOP = CATALOG["shop"]
COSMETICS = CATALOG["cosmetics"]
COSMETIC_NAMES = {row["id"]: row["name"] for row in COSMETICS}
STARTER_COSMETICS = json.loads(get_data(__package__, "starter_cosmetics.json"))
CASH = {row["id"]: row for row in CATALOG["cash_rewards"]}
BY_ID = {r["id"]: r for r in CHALLENGES}
CAREER_ACCESS = {
    row["id"]: (row["access"], row["unlock"]) for row in CATALOG["source_locations"]
}


def grindy_challenge_ids(challenges):
    excluded = {row["id"] for row in challenges if row.get("grindy", False)}
    while True:
        parents = {
            row["id"]
            for row in challenges
            if row["id"] not in excluded
            and not excluded.isdisjoint(row["native_children"])
        }
        if not parents:
            return excluded
        excluded.update(parents)


GRINDY_CHALLENGE_IDS = grindy_challenge_ids(CHALLENGES)


def roll_starter_cosmetics(random, excluded_rewards):
    eligible = [
        piece for piece in STARTER_COSMETICS if excluded_rewards.isdisjoint(piece[3])
    ]
    head = random.choice([piece for piece in eligible if piece[1] == "Head"])
    options = {}
    for piece in eligible:
        if piece[1] != "Head" and piece[2] in ("", head[2]):
            options.setdefault(piece[1], []).append(piece)
    outfit = [head, *(random.choice(variants) for variants in options.values())]
    return {slot: id_ for id_, slot, _, _ in outfit}, {
        reward for _, _, _, rewards in outfit for reward in rewards
    }


def select_challenges(
    skater,
    levels,
    source_rows,
    compile_logic,
    intrinsic_rules,
    *,
    shop_categories=(),
    shop_budget=0,
    disable_grindy_challenges=False,
    selected_checks=None,
):
    """share source rules and child nodes"""
    nodes, sources, cache = {}, {}, {}

    def encoded(groups):
        return [
            [
                item if count == 1 else {"item": item, "count": count}
                for item, count in group
            ]
            for group in groups
        ]

    def both(left, right):
        combined = []
        for a in left:
            for b in right:
                group = {}
                for item, count in a + b:
                    group[item] = max(group.get(item, 0), count)
                if not any(
                    all(group.get(item, 0) >= count for item, count in old)
                    for old in combined
                ):
                    combined = [
                        old
                        for old in combined
                        if not all(
                            dict(old).get(item, 0) >= count
                            for item, count in group.items()
                        )
                    ]
                    combined.append(sorted(group.items()))
        if len(combined) > 64 or any(len(group) > 64 for group in combined):
            raise ValueError("Challenge additional rule exceeds the client bounds")
        return combined

    for id_, row in source_rows.items():
        if row["level"] not in levels:
            continue
        automatic = [(levels[row["level"]] + " Access", 1)]
        if row.get("kind") == "mission":
            automatic.append((f"Unlock {levels[row['level']]} - {row['name']}", 1))
        sources[id_] = dict(
            id=id_,
            level=row["level"],
            kind=row["kind"],
            requires=both([automatic], compile_logic(row)),
        )

    def visit(id_, visiting=frozenset()):
        if id_ in cache:
            return cache[id_]
        row = BY_ID[id_]
        if disable_grindy_challenges and id_ in GRINDY_CHALLENGE_IDS:
            return False
        if row["purchase_category"] and row["purchase_category"] not in shop_categories:
            return False
        if row.get("shop_spend", 0) > shop_budget:
            return False
        if row["required_tags"] and not row["native_children"]:
            return False
        if (
            id_ in visiting
            or row["unsupported"]
            or intrinsic_rules.get(id_) is None
            or (row["skater"] and row["skater"] != skater["key"])
            or not set(row["map_levels"]) <= levels.keys()
        ):
            return False
        own_sources = [source for source in row["native_sources"] if source in sources]
        children = [
            child for child in row["native_children"] if visit(child, visiting | {id_})
        ]
        if len(own_sources) < row["source_count"] or len(children) < row["child_count"]:
            cache[id_] = False
            return False
        own_rule = intrinsic_rules[id_]
        for score_source in row["score_sources"]:
            own_rule = combine_alternatives(
                own_rule, source_rows[score_source]["requires"]
            )
        if row["type"] == "HighComboChallengeData":
            for source in own_sources:
                source_row = source_rows[source]
                if not source_row.get("approach_only"):
                    own_rule = combine_alternatives(own_rule, source_row["requires"])
        own = compile_logic({"requires": own_rule})
        blocked = blocked_trick_items(row["native_fields"].get("ForbiddenTricks", []))
        if blocked:
            own = [
                group for group in own if blocked.isdisjoint(item for item, _ in group)
            ]
            if not own:
                cache[id_] = False
                return False
        own = both(
            own, [[(levels[level] + " Access", 1) for level in row["map_levels"]]]
        )
        nodes[id_] = dict(
            id=id_,
            requires=own,
            sources=own_sources,
            source_count=row["source_count"],
            children=children,
            child_count=row["child_count"],
        )
        cache[id_] = True
        return True

    selected = [
        row
        for row in CHALLENGES
        if row["visible"]
        and (selected_checks is None or row["id"] in selected_checks)
        and visit(row["id"])
    ]
    budget = sum(
        row.get("kind") == "stat_point" and row["level"] in levels
        for row in source_rows.values()
    )
    selected = [
        row
        for row in selected
        if satisfied(
            row["id"],
            nodes,
            sources,
            lambda item, count: item != "Stat Point" or count <= budget,
        )
    ]
    retained = set()

    def keep(id_):
        if id_ not in retained:
            retained.add(id_)
            for child in nodes[id_]["children"]:
                keep(child)

    for row in selected:
        keep(row["id"])
    nodes = {id_: nodes[id_] for id_ in sorted(retained)}
    used_sources = {source for node in nodes.values() for source in node["sources"]}
    sources = {id_: sources[id_] for id_ in sorted(used_sources)}
    result = [
        dict(
            row,
            level="menu",
            key=str(row["id"]),
            kind="challenge",
            sources=row["proof_sources"],
            requires=encoded(nodes[row["id"]]["requires"]),
        )
        for row in selected
    ]
    return result, nodes, sources


def select_shop(random, count, max_price):
    eligible = [row for row in SHOP if row["price"] <= max_price]
    stock = eligible if count >= len(eligible) else random.sample(eligible, count)
    return [
        dict(row, level="menu", key=str(row["id"]), kind="shop", requires=[[]])
        for row in stock
    ]
