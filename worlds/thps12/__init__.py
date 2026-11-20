from math import ceil
from BaseClasses import Item, ItemClassification, Location, LocationProgressType, Region
from Options import OptionError
from worlds.AutoWorld import World, WebWorld
from .data import (
    GAME,
    SLOT_PROTOCOL,
    LOGIC_REVISION,
    LOCATION_METADATA,
    bundled_rules,
    career_sources,
    ITEM_IDS,
    LEVELS,
    LOCATIONS,
    GAPS,
    STAT_POINTS,
    VV_SYMBOLS,
    SKATER_BY_NAME,
    manifest,
    requirements,
    TRICKS,
    FILLER_ITEMS,
    COSMETIC_IDS,
    CASH_IDS,
    CHALLENGE_RULES,
    SHOP_ACCESS,
    SKATER_STATS,
    RANDOMIZED_STAT_SKATERS,
)
from .logic import STAT_NAMES
from .commerce import (
    BY_ID,
    CAREER_ACCESS,
    CASH,
    CHALLENGE_CATEGORIES,
    COSMETICS,
    COSMETIC_NAMES,
    SHOP,
    roll_starter_cosmetics,
    select_challenges,
    select_shop,
)
from .challenge_logic import satisfied as challenge_satisfied, item_requirements
from .options import THPS12Options, option_groups


class THPS12Item(Item):
    game = GAME


class THPS12Location(Location):
    game = GAME


class THPS12WebWorld(WebWorld):
    option_groups = option_groups


class THPS12World(World):
    """THPS1+2 world"""

    game = GAME
    options_dataclass = THPS12Options
    item_name_to_id = ITEM_IDS
    location_name_to_id = LOCATIONS
    topology_present = True
    ut_can_gen_without_yaml = True
    web = THPS12WebWorld()

    @staticmethod
    def interpret_slot_data(slot_data):
        data = slot_data.get("thps12") if isinstance(slot_data, dict) else None
        if not isinstance(data, dict) or data.get("protocol") != SLOT_PROTOCOL:
            raise OptionError(
                "Unsupported THPS1+2 slot data. Generate a new seed with the current APWorld."
            )
        if data.get("logic_revision") != LOGIC_REVISION:
            raise OptionError(
                "THPS1+2 logic differs from the seed. Use the APWorld that generated it."
            )
        return slot_data

    def goal_type(self, level, mission):
        shared = {
            "high_score": "high_score",
            "pro_score": "pro_score",
            "sick_score": "sick_score",
            "high_combo": "high_combo",
            "skate": "collect_skate",
            "tape": "secret_tape",
        }
        if mission["key"] in shared:
            return shared[mission["key"]]
        others = [m for m in level["missions"] if m["key"] not in shared]
        return "scripted_goal_" + str(
            next(i for i, row in enumerate(others, 1) if row["id"] == mission["id"])
        )

    def generate_early(self):
        slot = (
            getattr(self.multiworld, "re_gen_passthrough", {})
            .get(self.game, {})
            .get("thps12")
        )
        if slot is not None:
            self.tracker_slot = slot
            return
        self.check_percentages = self.options.location_type_filter.value
        self._pick_skater()
        starting_parks = self._pick_levels()
        self._pick_goals()
        self._pick_gaps()
        self._pick_symbols()
        self._pick_commerce()
        self._pick_stat_points()
        self._pick_opening(starting_parks)
        self.victory = self.build_victory()
        weights = self.options.filler_item_weights
        weights.verify_keys()
        self.filler_weights = {
            name: weight for name, weight in weights.value.items() if weight > 0
        }
        if not self.filler_weights:
            raise OptionError(
                "filler_item_weights must give at least one filler a positive weight"
            )

    def _pick_skater(self):
        pool = sorted(self.options.skater_pool.value, key=str.casefold)
        if not pool or any(name not in SKATER_BY_NAME for name in pool):
            raise OptionError("skater_pool must contain known skaters")
        self.selected_skater = SKATER_BY_NAME[self.random.choice(pool)]
        self.starter_rewards = set()
        if self.selected_skater["key"] in RANDOMIZED_STAT_SKATERS:
            baseline = [SKATER_STATS["createaskater"][stat] for stat in STAT_NAMES]
            self.random.shuffle(baseline)
            self.selected_skater = dict(self.selected_skater, starting_stats=baseline)
            if (
                self.selected_skater["key"] == "createaskater"
                and self.options.randomize_starter_cosmetics.value
            ):
                from_pool = {
                    COSMETIC_IDS[name]
                    for name in self.options.start_inventory_from_pool.value
                    if name in COSMETIC_IDS
                }
                outfit, self.starter_rewards = roll_starter_cosmetics(
                    self.random, from_pool
                )
                self.selected_skater["starter_pieces"] = outfit
                self.selected_skater["starter_rewards"] = sorted(self.starter_rewards)

    def _pick_levels(self):
        eligible = [
            level
            for level in LEVELS
            if self.options.level_pool.value.get(level["name"], 0)
        ]
        size = self.options.level_pool_size.value
        if not eligible or size > len(eligible):
            raise OptionError(
                "level_pool must enable parks and level_pool_size cannot exceed its size"
            )
        starting_parks = {level["key"] for level in eligible if level["missions"]}
        if not starting_parks:
            raise OptionError(
                "level_pool must include at least one park with career goals for the start"
            )
        selected = {
            level["key"]
            for level in (self.random.sample(eligible, size) if size else eligible)
        }
        while selected.isdisjoint(starting_parks):
            selected = {level["key"] for level in self.random.sample(eligible, size)}
        self.active_levels = [level for level in LEVELS if level["key"] in selected]
        return starting_parks

    def _is_goal_type_target(self, level, mission):
        return (
            not level["competition"]
            and self.goal_type(level, mission)
            == self.options.completion_goal_type.current_key
        )

    def _pick_goals(self):
        self.selected_goals = []
        percent = self.check_percentages["objectives"]
        if not percent:
            return
        mode = self.options.completion_goal.current_key
        for level in self.active_levels:
            goals = level["missions"]
            forced = [
                m
                for m in goals
                if (mode == "gold_medals" and m["key"] == "gold_medal")
                or (mode == "goal_type" and self._is_goal_type_target(level, m))
            ]
            count = max(len(forced), ceil(len(goals) * percent / 100))
            chosen = {
                m["id"]
                for m in forced
                + self.random.sample(
                    [m for m in goals if m not in forced], count - len(forced)
                )
            }
            self.selected_goals.extend(
                dict(m, level=level["key"]) for m in goals if m["id"] in chosen
            )

    def _pick_gaps(self):
        percent = self.check_percentages["gaps"]
        self.gaps = []
        for level in self.active_levels:
            choices = [g for g in GAPS if g["level"] == level["key"]]
            chosen = {
                g["id"]
                for g in self.random.sample(choices, ceil(len(choices) * percent / 100))
            }
            self.gaps.extend(g for g in choices if g["id"] in chosen)

    def _sample_checks(self, rows, kind):
        count = ceil(len(rows) * self.check_percentages[kind] / 100)
        if count == len(rows):
            return rows
        selected = {row["id"] for row in self.random.sample(rows, count)}
        return [row for row in rows if row["id"] in selected]

    def _pick_symbols(self):
        selected = {level["key"] for level in self.active_levels}
        candidates = [symbol for symbol in VV_SYMBOLS if symbol["level"] in selected]
        self.vv_symbols = self._sample_checks(candidates, "vv symbols")
        if self.vv_symbols and not (
            self.selected_goals or self.gaps or self.check_percentages["stat points"]
        ):
            career_parks = {
                level["key"] for level in self.active_levels if level["missions"]
            }
            openers = [
                symbol for symbol in candidates if symbol["level"] in career_parks
            ]
            if openers and not any(
                symbol["level"] in career_parks for symbol in self.vv_symbols
            ):
                self.vv_symbols[-1] = self.random.choice(openers)

    def _pick_commerce(self):
        source_rows = career_sources(self.vv_symbols, self.selected_skater)
        self.shop = (
            select_shop(
                self.random,
                self.options.shop_check_count.value,
                self.options.shop_max_price.value,
            )
            if self.options.shop_checks.value
            else []
        )
        self.shop_budget = sum(row["price"] for row in self.shop)
        selected_challenges = set()
        for option_name, categories in CHALLENGE_CATEGORIES.items():
            option = getattr(self.options, option_name)
            option.verify_keys()
            option.verify_values()
            for category, ids in categories.items():
                if option.value.get(category):
                    selected_challenges.update(ids)
        if not self.options.hidden_challenge_checks.value:
            selected_challenges = {
                id_
                for id_ in selected_challenges
                if BY_ID[id_]["native_fields"].get("bUserFacing", True)
            }
        self.challenges, self.challenge_rules, self.challenge_sources = (
            select_challenges(
                self.selected_skater,
                {l["key"]: l["name"] for l in self.active_levels},
                source_rows,
                self.logic,
                CHALLENGE_RULES,
                shop_categories={row["purchase_category"] for row in self.shop},
                shop_budget=self.shop_budget,
                selected_checks=selected_challenges,
                disable_grindy_challenges=bool(
                    self.options.disable_grindy_challenges.value
                ),
            )
            if self.options.challenge_checks.value
            else ([], {}, {})
        )
        self.shop_stages = (
            min(self.options.shop_unlock_stages.value, len(self.shop))
            if self.shop
            else 1
        )
        stock = self.shop.copy()
        if self.shop_stages > 1:
            self.random.shuffle(stock)
            stock.sort(key=lambda row: row["price"])
        for index, row in enumerate(stock):
            row["shop_stage"] = index % self.shop_stages + 1
        self.cash_items = (
            [
                CASH[id_]["name"]
                for row in self.challenges
                for id_ in row["cash_rewards"]
            ]
            if self.shop
            else []
        )
        if self.shop:
            cash_values = {row["name"]: row["amount"] for row in CASH.values()}
            shortfall = max(
                0, self.shop_budget - sum(cash_values[name] for name in self.cash_items)
            )
            for name, amount in sorted(
                cash_values.items(), key=lambda entry: -entry[1]
            ):
                copies, shortfall = divmod(shortfall, amount)
                self.cash_items.extend([name] * copies)
            if shortfall:
                self.cash_items.append(min(cash_values, key=cash_values.get))
        self.commerce = self.challenges + self.shop

    def _pick_stat_points(self):
        selected = {level["key"] for level in self.active_levels}
        needs_stats = any(
            item == "Stat Point"
            for row in self.selected_goals + self.gaps + self.vv_symbols + self.commerce
            for item, count in self.pool_requirements(row)
        )
        self.stat_points = (
            [
                dict(p, requires=p["layout_requires"][self.selected_skater["style"]])
                for p in STAT_POINTS
                if p["level"] in selected
            ]
            if self.check_percentages["stat points"] or needs_stats
            else []
        )
        self.selected_stats = self._sample_checks(self.stat_points, "stat points")
        self.fixed_stat_locations = {row["id"] for row in self.stat_points} - {
            row["id"] for row in self.selected_stats
        }
        self.rows = (
            self.selected_goals
            + self.gaps
            + self.stat_points
            + self.vv_symbols
            + self.commerce
        )
        self.victory_rows = (
            self.selected_goals
            + self.gaps
            + self.vv_symbols
            + self.commerce
            + self.selected_stats
        )
        if not self.victory_rows:
            raise OptionError("Enable at least one available check")
        for row in self.rows:
            if row.get("kind") == "challenge":
                continue  # selection already checked feasible stat budgets
            if not any(
                all(
                    item != "Stat Point" or count <= len(self.stat_points)
                    for item, count in group
                )
                for group in self.logic(row)
            ):
                raise OptionError(
                    f"{row['name']} needs more stat upgrades than the selected parks contain"
                )

    def _pick_opening(self, starting_parks):
        opening = []
        for row in self.rows:
            if row["level"] not in starting_parks:
                continue
            for group in self.logic(row):
                if all(item != "Stat Point" for item, count in group):
                    rank = (
                        row["id"] in self.fixed_stat_locations,
                        len(group) + (row in self.selected_goals),
                        row["id"],
                    )
                    opening.append((rank, row, group))
        if not opening:
            raise OptionError(
                "No selected check in a park with career goals is reachable without stat upgrades. Enable checks in another park."
            )
        # prefer a check that can hold a shuffled item
        _, self.opening, self.opening_requirements = min(
            opening, key=lambda value: value[0]
        )
        self.starting_level = next(
            level
            for level in self.active_levels
            if level["key"] == self.opening["level"]
        )

    def logic(self, row):
        return requirements(row["requires"], self.selected_skater)

    def received_cash(self, state):
        return sum(
            cash["amount"] * state.count(cash["name"], self.player)
            for cash in CASH.values()
        )

    def shop_funded(self, state, stage):
        # worst-case spending across unlocked stages requires a budget that covers every AP purchase
        return (stage == 1 or state.has(SHOP_ACCESS, self.player, stage - 1)) and (
            self.received_cash(state) >= self.shop_budget
        )

    def purchase_challenge_in_logic(self, state, challenge_id):
        challenge = BY_ID[challenge_id]
        category = challenge["purchase_category"]
        spend = challenge.get("shop_spend", 0)
        if not category and not spend:
            return True
        cash = self.received_cash(state)
        stage = state.count(SHOP_ACCESS, self.player) + 1
        if spend:
            prices = [
                row["price"]
                for row in self.shop
                if row["shop_stage"] <= stage and row["price"] <= cash
            ]
            if cash < spend or sum(prices) < spend:
                return False
            if cash >= spend + max(prices) - 1:
                return True
            # keep sums below the target and stop when a purchase can cross it within budget
            sums = 1
            mask = (1 << spend) - 1
            for price in prices:
                lo = max(0, spend - price)
                hi = min(spend - 1, cash - price)
                if (sums >> lo) & ((1 << (hi - lo + 1)) - 1):
                    return True
                sums = (sums | (sums << price)) & mask
            return False
        return any(
            row["purchase_category"] == category
            and row["shop_stage"] <= stage
            and row["price"] <= cash
            for row in self.shop
        )

    def pool_requirements(self, row):
        if row.get("kind") == "challenge":
            return item_requirements(
                row["id"], self.challenge_rules, self.challenge_sources
            )
        return (entry for group in self.logic(row) for entry in group)

    def build_victory(self):
        mode = self.options.completion_goal.current_key
        objectives = self.selected_goals
        if mode in ("levels", "level_tour"):
            groups = [
                [m["id"] for m in objectives if m["level"] == level["key"]]
                for level in self.active_levels
            ]
            groups = [group for group in groups if group]
            thresholds = [
                (
                    len(g)
                    if mode == "levels"
                    else min(len(g), self.options.required_objectives_per_level.value)
                )
                for g in groups
            ]
            needed = (
                min(len(groups), self.options.required_levels.value)
                if mode == "levels"
                else len(groups)
            )
        else:
            if mode == "objectives":
                rows = objectives
                target = self.options.required_objectives.value
            elif mode == "gold_medals":
                rows = [m for m in objectives if m["key"] == "gold_medal"]
                target = self.options.required_gold_medals.value
            elif mode == "goal_type":
                levels = {level["key"]: level for level in self.active_levels}
                rows = [
                    mission
                    for mission in objectives
                    if self._is_goal_type_target(levels[mission["level"]], mission)
                ]
                target = len(rows)
            elif mode == "gap_hunt":
                rows = self.gaps
                target = ceil(
                    len(rows) * self.options.required_gap_percentage.value / 100
                )
            elif mode == "collectibles":
                rows = self.selected_stats + self.vv_symbols
                target = self.options.required_collectibles.value
            else:
                rows = self.victory_rows
                target = self.options.required_checks.value
            groups = [[row["id"] for row in rows]]
            thresholds = [min(target, len(rows))]
            needed = 1
        if not groups or any(not group for group in groups) or not needed:
            raise OptionError(
                f"completion_goal '{mode}' has no matching selected locations"
            )
        return {
            "mode": mode,
            "groups": [
                {"locations": group, "required": count}
                for group, count in zip(groups, thresholds)
            ],
            "required_groups": needed,
        }

    def _connect_level(self, menu, level):
        region = Region(level["name"], self.player, self.multiworld)
        self.multiworld.regions.append(region)
        menu.connect(
            region,
            rule=lambda state, access=f'{level["name"]} Access': state.has(
                access, self.player
            ),
        )
        return region

    def _add_victory(self, menu, victory):
        complete = THPS12Location(self.player, "Career Complete", None, menu)
        complete.place_locked_item(self.create_item("Victory"))
        menu.locations.append(complete)
        targets = [
            (
                tuple(self.location_id_to_name[id_] for id_ in group["locations"]),
                group["required"],
            )
            for group in victory["groups"]
        ]
        complete.access_rule = (
            lambda state: sum(
                sum(state.can_reach_location(name, self.player) for name in names)
                >= count
                for names, count in targets
            )
            >= victory["required_groups"]
        )

    def create_regions(self):
        if hasattr(self, "tracker_slot"):
            self.create_tracker_regions()
            return
        menu = Region("Menu", self.player, self.multiworld)
        self.multiworld.regions.append(menu)
        for row in self.commerce:
            location = THPS12Location(self.player, row["name"], row["id"], menu)
            if row["kind"] == "challenge":
                location.access_rule = lambda state, id_=row["id"]: challenge_satisfied(
                    id_,
                    self.challenge_rules,
                    self.challenge_sources,
                    lambda item, count: state.has(item, self.player, count),
                    lambda key: self.purchase_challenge_in_logic(state, key),
                )
            else:
                location.access_rule = lambda state, stage=row[
                    "shop_stage"
                ]: self.shop_funded(state, stage)
            menu.locations.append(location)
        for level in self.active_levels:
            region = self._connect_level(menu, level)
            for row in self.rows:
                if row["level"] != level["key"]:
                    continue
                name = self.location_id_to_name[row["id"]]
                location = THPS12Location(self.player, name, row["id"], region)
                region.locations.append(location)
                groups = self.logic(row)
                unlock = f"Unlock {name}" if row in self.selected_goals else None
                location.access_rule = lambda state, groups=groups, unlock=unlock: (
                    (not unlock or state.has(unlock, self.player))
                    and any(
                        all(
                            state.has(item, self.player, count) for item, count in group
                        )
                        for group in groups
                    )
                )
        self._add_victory(menu, self.victory)
        for id_ in sorted(self.fixed_stat_locations):
            name = self.location_id_to_name[id_]
            self.multiworld.get_location(name, self.player).place_locked_item(
                self.create_item("Stat Point")
            )

    def create_tracker_regions(self):
        slot = self.tracker_slot
        rows = {
            entry["id"] if isinstance(entry, dict) else entry: (
                entry if isinstance(entry, dict) else {}
            )
            for entry in slot["locations"]
        }
        excluded_locations = set(slot["excluded_locations"])
        fixed_stat_locations = set(slot["fixed_stat_locations"])
        active_levels = set(slot["active_levels"])
        menu = Region("Menu", self.player, self.multiworld)
        self.multiworld.regions.append(menu)
        regions = {"menu": menu}
        for level in LEVELS:
            if level["key"] in active_levels:
                regions[level["key"]] = self._connect_level(menu, level)
        self.shop_stages = slot["shop_stages"]
        self.shop = [
            dict(row, shop_stage=rows[row["id"]].get("shop_stage", 1))
            for row in SHOP
            if row["id"] in rows
        ]
        self.shop_budget = sum(row["price"] for row in self.shop)

        item_names = self.item_id_to_name
        location_names = self.location_id_to_name
        baseline = bundled_rules(slot["selected_skater"]["key"])

        def groups(section, id_, override):
            encoded = baseline[section][id_] if override is None else override
            return [
                [
                    (
                        (item_names[entry], 1)
                        if isinstance(entry, int)
                        else (item_names[entry["item"]], entry["count"])
                    )
                    for entry in group
                ]
                for group in encoded
            ]

        nodes, sources = {}, {}
        challenge_overrides = slot["challenge_rule_overrides"]
        source_overrides = slot["challenge_source_overrides"]

        def load_challenge(id_):
            if id_ in nodes:
                return
            model = BY_ID[id_]
            changes = challenge_overrides.get(str(id_), {})
            children = changes.get("children", model["native_children"])
            evidence = changes.get("sources", model["native_sources"])
            nodes[id_] = dict(
                requires=groups("challenge_rules", id_, changes.get("requires")),
                children=children,
                sources=evidence,
                source_count=model["source_count"],
                child_count=model["child_count"],
            )
            for source in evidence:
                if source not in sources:
                    sources[source] = dict(
                        requires=groups(
                            "challenge_sources",
                            source,
                            source_overrides.get(str(source)),
                        )
                    )
            for child in children:
                load_challenge(child)

        for id_ in rows:
            if LOCATION_METADATA[id_][1] == "challenge":
                load_challenge(id_)

        for id_, row in rows.items():
            level, kind, _ = LOCATION_METADATA[id_]
            region = regions[level]
            location = THPS12Location(self.player, location_names[id_], id_, region)
            if id_ in excluded_locations:
                location.progress_type = LocationProgressType.EXCLUDED
            if kind == "shop":
                location.access_rule = lambda state, stage=row.get(
                    "shop_stage", 1
                ): self.shop_funded(state, stage)
            elif id_ in nodes:
                location.access_rule = lambda state, id_=id_: challenge_satisfied(
                    id_,
                    nodes,
                    sources,
                    lambda item, count: state.has(item, self.player, count),
                    lambda key: self.purchase_challenge_in_logic(state, key),
                )
            else:
                permissions = [item_names[item] for item in set(CAREER_ACCESS[id_])]
                location.access_rule = (
                    lambda state, required=permissions, alternatives=groups(
                        "locations", id_, row.get("requires")
                    ): (
                        all(state.has(item, self.player) for item in required)
                        and any(
                            all(
                                state.has(item, self.player, count)
                                for item, count in group
                            )
                            for group in alternatives
                        )
                    )
                )
            region.locations.append(location)
            if kind == "stat_point" and id_ in fixed_stat_locations:
                location.place_locked_item(self.create_item("Stat Point"))
        self._add_victory(menu, slot["victory"])

    def create_items(self):
        if hasattr(self, "tracker_slot"):
            return  # UT supplies received items
        required = {f'{level["name"]} Access' for level in self.active_levels} | set(
            TRICKS
        )
        required.update(
            f'Unlock {self.location_id_to_name[row["id"]]}'
            for row in self.selected_goals
        )
        required.update(
            item
            for row in self.rows
            for item, count in self.pool_requirements(row)
            if item != "Stat Point"
        )
        start = {f'{self.starting_level["name"]} Access'} | {
            item for item, count in self.opening_requirements
        }
        if self.opening in self.selected_goals:
            start.add(f'Unlock {self.location_id_to_name[self.opening["id"]]}')
        available = len(self.multiworld.get_unfilled_locations(self.player))
        stats = len(self.selected_stats)
        remaining = sorted(required - start)
        remaining.extend([SHOP_ACCESS] * (self.shop_stages - 1))
        self.random.shuffle(remaining)
        cash_items = self.cash_items
        if cash_items:
            # cash must be placeable before shops.
            # leave room for park access and stat items in small seeds
            park_checks = sum(row["level"] != "menu" for row in self.rows) - len(
                self.fixed_stat_locations
            )
            cash_slots = max(1, park_checks - len(remaining) - stats)
            if len(cash_items) > cash_slots:
                cash_items = sorted(
                    cash_items, key=lambda name: CASH[CASH_IDS[name]]["amount"]
                )
                for name in cash_items[:-cash_slots]:
                    self.push_precollected(self.create_item(name))
                cash_items = cash_items[-cash_slots:]
        while len(remaining) + stats + len(cash_items) > available:
            if not remaining:
                raise OptionError(
                    "Selected locations cannot hold the required stat upgrades and shop cash"
                )
            self.push_precollected(self.create_item(remaining.pop()))
        for name in sorted(start):
            self.push_precollected(self.create_item(name))
        precollected = {
            item.code for item in self.multiworld.precollected_items[self.player]
        }
        for reward in sorted(self.starter_rewards - precollected):
            self.push_precollected(self.create_item(COSMETIC_NAMES[reward]))
        pool = [self.create_item(name) for name in remaining + cash_items] + [
            self.create_item("Stat Point") for _ in range(stats)
        ]
        rewards = {reward for row in self.challenges for reward in row["rewards"]} | {
            row["reward"] for row in self.shop
        }
        cosmetic_names = [
            row["name"]
            for row in COSMETICS
            if row["id"] in rewards - self.starter_rewards
        ]
        self.random.shuffle(cosmetic_names)
        pool += [
            self.create_item(name) for name in cosmetic_names[: available - len(pool)]
        ]
        pool += [
            self.create_item(name)
            for name in self.random.choices(
                list(self.filler_weights),
                weights=list(self.filler_weights.values()),
                k=available - len(pool),
            )
        ]
        self.multiworld.itempool.extend(pool)

    def get_filler_item_name(self):
        return self.random.choices(
            list(self.filler_weights), weights=list(self.filler_weights.values())
        )[0]

    def create_item(self, name):
        if name == "+1 Second":
            classification = ItemClassification.useful
        elif name in FILLER_ITEMS or name in COSMETIC_IDS:
            classification = ItemClassification.filler
        else:
            classification = ItemClassification.progression
        return THPS12Item(
            name,
            classification,
            None if name == "Victory" else ITEM_IDS[name],
            self.player,
        )

    def set_rules(self):
        self.multiworld.completion_condition[self.player] = lambda state: state.has(
            "Victory", self.player
        )

    def fill_slot_data(self):
        data = manifest(
            self.gaps,
            self.stat_points,
            self.vv_symbols,
            self.selected_skater,
            missions=self.selected_goals,
            active_levels=self.active_levels,
            victory=self.victory,
            commerce=self.commerce,
            challenge_rules=self.challenge_rules,
            challenge_sources=self.challenge_sources,
            shop_stages=self.shop_stages,
            fixed_stat_locations=self.fixed_stat_locations,
        )
        data["excluded_locations"] = sorted(
            location.address
            for location in self.get_locations()
            if location.address is not None
            and location.progress_type == LocationProgressType.EXCLUDED
        )
        return {"thps12": data}
