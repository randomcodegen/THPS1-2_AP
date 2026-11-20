"""turn rules into the client's format"""

import copy
from itertools import combinations
import json
from math import comb

STYLES = ("street", "park", "vert")
STAT_NAMES = (
    "Air",
    "Hangtime",
    "Ollie",
    "Speed",
    "Spin",
    "Switch",
    "Flip Speed",
    "Rail Balance",
    "Lip Balance",
    "Manual Balance",
)


def load_json(text):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f"Duplicate JSON key: {key}")
            result[key] = value
        return result

    if len(text) > 4 * 1024 * 1024:
        raise ValueError("Logic JSON exceeds 4 MiB")

    def invalid_constant(value):
        raise ValueError(f"Invalid JSON constant: {value}")

    return json.loads(
        text.lstrip("\ufeff"), object_pairs_hook=unique, parse_constant=invalid_constant
    )


def compact_alternatives(groups):
    result = []
    for group in groups:
        counts = {}
        stats = {}
        for value in group:
            if isinstance(value, dict) and "stat" in value:
                stats[value["stat"]] = max(stats.get(value["stat"], 0), value["value"])
                continue
            item, count = (
                (value, 1)
                if isinstance(value, str)
                else (value["item"], value["count"])
            )
            counts[item] = max(counts.get(item, 0), count)
        if len(counts) + len(stats) > 64:
            raise ValueError("Rule exceeds 64 items per alternative")
        normalized = [
            item if count == 1 else {"item": item, "count": count}
            for item, count in sorted(counts.items())
        ]
        normalized += [
            {"stat": stat, "value": value} for stat, value in sorted(stats.items())
        ]
        if normalized not in result:
            result.append(normalized)
        if len(result) > 64:
            raise ValueError("Rule exceeds 64 alternatives")
    return result


def combine_alternatives(left, right):
    return compact_alternatives(a + b for a in left for b in right)


def compile_rule(rule, items, goals, default=None):
    fallback = copy.deepcopy(default if default is not None else [[]])

    def goal_item(value):
        if type(value) is not int or value not in goals:
            raise ValueError(f"Unknown goal_id: {value}")
        return goals[value]

    def visit(value, depth=0):
        if depth > 16:
            raise ValueError("Logic nesting exceeds 16 levels")
        if value is None:
            return copy.deepcopy(fallback)
        if isinstance(value, str):
            if value not in items:
                raise ValueError(f"Unknown requirement item: {value}")
            return [[value]]
        if isinstance(value, list):
            if len(value) > 64:
                raise ValueError("Rule list exceeds 64 entries")
            return (
                compact_alternatives(
                    group for child in value for group in visit(child, depth + 1)
                )
                if value
                else [[]]
            )
        if not isinstance(value, dict):
            raise ValueError("Expected null, item, array or rule object")
        if "item" in value:
            if (
                set(value) != {"item", "count"}
                or not isinstance(value["item"], str)
                or value["item"] not in items
                or type(value["count"]) is not int
                or not 1 <= value["count"] <= 50
            ):
                raise ValueError("Invalid counted item requirement")
            return [[copy.deepcopy(value)]]
        if set(value) - {"any", "all", "count", "goal_id", "goal_ids", "stats"}:
            raise ValueError(
                f"Unknown rule fields: {sorted(set(value) - {'any', 'all', 'count', 'goal_id', 'goal_ids', 'stats'})}"
            )
        result = [[]]
        if "stats" in value:
            targets = value["stats"]
            if (
                not isinstance(targets, dict)
                or not targets
                or set(targets) - set(STAT_NAMES)
                or any(
                    type(target) is not int or not 0 <= target <= 10
                    for target in targets.values()
                )
            ):
                raise ValueError(
                    "stats requires known stat names and integer targets from 0 to 10"
                )
            result = [
                [
                    {"stat": stat, "value": target}
                    for stat, target in sorted(targets.items())
                ]
            ]
        if "all" in value:
            if not isinstance(value["all"], list) or len(value["all"]) > 64:
                raise ValueError("all must be a bounded array")
            for child in value["all"]:
                result = combine_alternatives(result, visit(child, depth + 1))
        if "any" in value:
            choices, count = value["any"], value.get("count", 1)
            if (
                not isinstance(choices, list)
                or not 1 <= len(choices) <= 64
                or type(count) is not int
                or not 1 <= count <= len(choices)
            ):
                raise ValueError("Invalid any/count requirement")
            if comb(len(choices), count) > 64:
                raise ValueError("any/count exceeds 64 combinations")
            parsed = [visit(child, depth + 1) for child in choices]
            alternatives = []
            for selected in combinations(parsed, count):
                combined = [[]]
                for child in selected:
                    combined = combine_alternatives(combined, child)
                alternatives = compact_alternatives(alternatives + combined)
            result = combine_alternatives(result, alternatives)
        elif "count" in value:
            raise ValueError("count requires any or item")
        if "goal_id" in value:
            result = combine_alternatives(result, [[goal_item(value["goal_id"])]])
        if "goal_ids" in value:
            if not isinstance(value["goal_ids"], list) or len(value["goal_ids"]) > 64:
                raise ValueError("goal_ids must be a bounded array")
            result = combine_alternatives(
                result, [[goal_item(goal) for goal in value["goal_ids"]]]
            )
        return compact_alternatives(result)

    return visit(rule)


def apply_logic(catalog, document, items):
    sections = {"objectives", "gaps", "stat_points", "vv_symbols"}
    if (
        not isinstance(document, dict)
        or set(document) - sections - {"_instructions", "_goal_ids"}
        or not sections <= set(document)
    ):
        raise ValueError("Expected objectives, gaps, stat_points and vv_symbols tables")
    result = copy.deepcopy(catalog)
    levels = result["levels"]
    expected_levels = {level["key"] for level in levels}
    expected_goals = {
        level["key"]: {
            str(index): mission["name"]
            for index, mission in enumerate(level["missions"], 1)
        }
        for level in levels
    }
    if "_goal_ids" in document and document["_goal_ids"] != expected_goals:
        raise ValueError("Read-only _goal_ids do not match the catalogue")

    def table(value, expected, context):
        if not isinstance(value, dict) or set(value) != set(expected):
            raise ValueError(f"{context} keys do not match the location catalogue")

    def compile_table(section, rows, level, goals, style=None):
        source = document[section] if style is None else document[section][style]
        table(
            source[level],
            (row["name"] for row in rows),
            f"{section}/{style or ''}/{level}",
        )
        for row in rows:
            try:
                rule = compile_rule(
                    source[level][row["name"]], items, goals, row["requires"]
                )
            except ValueError as error:
                raise ValueError(
                    f"{section}/{style or ''}/{level}/{row['name']}: {error}"
                ) from error
            if style is None:
                row["requires"] = rule
            else:
                row.setdefault("layout_requires", {})[style] = rule

    for section in sections - {"stat_points"}:
        table(document[section], expected_levels, section)
    table(document["stat_points"], STYLES, "stat_points layouts")
    for style in STYLES:
        table(document["stat_points"][style], expected_levels, f"stat_points/{style}")
    for level in levels:
        key = level["key"]
        goals = {
            index: f"Unlock {level['name']} - {mission['name']}"
            for index, mission in enumerate(level["missions"], 1)
        }
        compile_table("objectives", level["missions"], key, goals)
        compile_table(
            "gaps", [g for g in result["gaps"] if g["level"] == key], key, goals
        )
        compile_table(
            "vv_symbols",
            [s for s in result["vv_symbols"] if s["level"] == key],
            key,
            goals,
        )
        points = [p for p in result["stat_points"] if p["level"] == key]
        for style in STYLES:
            compile_table("stat_points", points, key, goals, style)
    return result
