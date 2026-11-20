"""generate editable rules and challenge dependencies"""

import copy

TRICK_ITEMS_BY_TAG = {
    "FlipTricks": "Flip Tricks",
    "GrabTricks": "Grab Tricks",
    "GrindTricks": "Grind Tricks",
    "LipTricks": "Lip Tricks",
    "FlatlandTricks": "Manual Tricks",
    "Revert": "Reverts",
    "SpecialTricks": "Special Tricks",
    "WallTricks": "Wallrides",
}


def blocked_trick_items(native_tags):
    return {
        TRICK_ITEMS_BY_TAG[tag]
        for path in native_tags
        if (tag := path.rsplit(".", 1)[-1]) in TRICK_ITEMS_BY_TAG
    }


def editable_rows(catalog):
    return [row for row in catalog["challenges"] if not row["unsupported"]]


def rule_key(row):
    return (
        row["name"]
        if row["visible"]
        else f"@{row['asset'].rsplit('.', 1)[-1]} [{row['id']}]"
    )


def document(catalog):
    return {
        "_schema": 1,
        "_instructions": {
            "inheritance": "Goal/gap/stat/VV routes and children are inherited automatically.",
            "rules": "These rules replace only the additional trick/stat requirements. null restores the default.",
            "syntax": "Use the location logic all/any/count/stats syntax. Use full Unlock park goal item names, not local goal_id numbers.",
            "hidden": "Keys starting @ are native dependencies, not extra AP locations. Their rules can also be edited.",
        },
        "challenges": {
            rule_key(row): (
                copy.deepcopy(row["native_rule"]) if row["logic_mapped"] else None
            )
            for row in editable_rows(catalog)
        },
    }


def validate(document, catalog, items, compile_rule):
    if (
        not isinstance(document, dict)
        or type(document.get("_schema")) is not int
        or document["_schema"] != 1
        or set(document) - {"_schema", "_instructions", "challenges"}
    ):
        raise ValueError("Expected challenge logic schema 1")
    table = document.get("challenges")
    expected = {rule_key(row) for row in editable_rows(catalog)}
    if not isinstance(table, dict) or set(table) != expected:
        raise ValueError("Challenge names do not match the complete editable catalogue")
    result = {}
    for row in catalog["challenges"]:
        if row["unsupported"]:
            continue
        value = table[rule_key(row)]
        if not row["logic_mapped"] and value is None:
            result[row["id"]] = None
            continue
        try:
            default = compile_rule(row["native_rule"], items, {})
            result[row["id"]] = compile_rule(value, items, {}, default)
        except ValueError as error:
            raise ValueError(f"{row['name']} [{row['id']}]: {error}") from error
    return result


def satisfied(root, nodes, sources, owns, allows=lambda _: True):
    """check requirements and the number of satisfied sources and children"""
    cache = {}

    def groups(rule):
        return any(all(owns(item, count) for item, count in group) for group in rule)

    def visit(key):
        if key not in cache:
            node = nodes[key]
            cache[key] = (
                allows(key)
                and groups(node["requires"])
                and sum(
                    groups(sources[source]["requires"]) for source in node["sources"]
                )
                >= node["source_count"]
                and sum(visit(child) for child in node["children"])
                >= node["child_count"]
            )
        return cache[key]

    return visit(root)


def item_requirements(root, nodes, sources):
    """return all possible branch items for the pool. access check uses satisfied()"""
    seen = set()

    def visit(key):
        if key in seen:
            return
        seen.add(key)
        node = nodes[key]
        for group in node["requires"]:
            yield from group
        for source in node["sources"]:
            for group in sources[source]["requires"]:
                yield from group
        for child in node["children"]:
            yield from visit(child)

    return visit(root)
