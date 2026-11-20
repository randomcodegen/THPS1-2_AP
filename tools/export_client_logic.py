"""generate the client rule tables from the apworld rules"""

from importlib import import_module
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import sys

if __name__ == "__main__":
    sys.dont_write_bytecode = True
    root = Path(__file__).resolve().parents[1]
    spec = spec_from_file_location("_thps12_export", root / "worlds/thps12/__init__.py")
    sys.modules[spec.name] = module_from_spec(spec)
    data = import_module(f"{spec.name}.data")
    output = Path(sys.argv[1])
    output.mkdir(parents=True, exist_ok=True)
    profile = json.loads((root / "client/profiles/commerce.json").read_bytes())
    career = profile["source_locations"]
    career_ids = set(data.LOCATION_METADATA) - {
        row["id"] for row in data.SHOP + data.CHALLENGES
    }
    if career_ids != {row["id"] for row in career}:
        raise ValueError("Career and client catalogs contain different location IDs.")
    for row in career:
        level, kind, key = data.LOCATION_METADATA[row["id"]]
        if (level, kind) != (row["level"], row["kind"]) or (
            kind == "mission" and key != row["mission"]
        ):
            raise ValueError(f"Catalogs disagree for location {row['id']}")
    native_challenges = {row["id"]: row for row in profile["challenges"]}
    for skater in data.SKATERS:
        for id_ in data.bundled_rules(skater["key"])["challenge_rules"]:
            model = data.BY_ID[id_]
            native = native_challenges[id_]
            if native["skater"] != model["skater"]:
                raise ValueError(f"Catalogs disagree on skater for challenge {id_}")
            if native.get("shop_spend") != model.get("shop_spend"):
                raise ValueError(f"Catalogs disagree on spending for challenge {id_}")
            if native.get("medal_milestone") != model.get("medal_milestone"):
                raise ValueError(
                    f"Catalogs disagree on medal evidence for challenge {id_}"
                )
            for field in (
                "native_sources",
                "native_children",
                "source_count",
                "child_count",
            ):
                if native[field] != model[field]:
                    raise ValueError(
                        f"Catalogs disagree on {field} for challenge {id_}"
                    )
    tables = {
        "career_keys": {
            row["id"]: data.LOCATION_METADATA[row["id"]][2] for row in career
        },
        "skaters": {
            skater["key"]: data.bundled_rules(skater["key"]) for skater in data.SKATERS
        },
    }
    # short adjacent raw literals avoid MSVC's per-literal length limit
    payload = json.dumps(tables, ensure_ascii=True, separators=(",", ":"))
    if len(payload) > 4 * 1024 * 1024:
        raise ValueError(
            "The bundled logic catalog exceeds the client's JSON size limit."
        )
    literals = "\n".join(
        'R"logic(' + payload[i : i + 8000] + ')logic"'
        for i in range(0, len(payload), 8000)
    )
    (output / "logic_catalog.hpp").write_text(
        '#pragma once\ninline constexpr char logic_revision[] = "'
        + data.LOGIC_REVISION
        + '";\ninline constexpr char logic_catalog_json[] =\n'
        + literals
        + ";\n",
        encoding="utf-8",
    )
