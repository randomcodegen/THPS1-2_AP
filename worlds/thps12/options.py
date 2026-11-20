from dataclasses import dataclass
from Options import (
    PerGameCommonOptions,
    Range,
    Toggle,
    DefaultOnToggle,
    OptionSet,
    OptionCounter,
    Choice,
    OptionGroup,
    StartInventoryPool,
)
from .commerce import CHALLENGE_CATEGORIES, SHOP
from .data import SKATER_BY_NAME, LEVELS


class SkaterPool(OptionSet):
    """Randomly select one skater from this list."""

    display_name = "Skater Pool"
    valid_keys = frozenset(SKATER_BY_NAME)
    default = frozenset(list(SKATER_BY_NAME)[:21])


class RandomizeStarterCosmetics(DefaultOnToggle):
    """Roll the Create-A-Skater outfit from random in-game cosmetics, including shop and challenge rewards.
    The rolled cosmetics start unlocked and are removed from the shuffled pool.
    """

    display_name = "Randomize Starter Cosmetics"


class LevelPool(OptionCounter):
    """Randomly select levels from this pool: 1 includes a level, 0 excludes it.
    One level with career goals is required as a starting level."""

    display_name = "Level Pool"
    valid_keys = frozenset(level["name"] for level in LEVELS)
    min = 0
    max = 1
    default = {name: 1 for name in valid_keys}


class LevelPoolSize(Range):
    """Randomly choose this many levels for the seed. Zero uses the complete pool."""

    display_name = "Level Pool Size"
    range_start = 0
    range_end = 19
    default = 0


class LocationTypeFilter(OptionCounter):
    """Percentages of checks randomly selected from the active levels.
    Objectives and gaps are sampled per level.
    VV symbols and stat points are sampled across all active parks.
    Zero and omitted entries disable that check type."""

    display_name = "Location Type Filter"
    default = {"objectives": 100, "stat points": 100, "vv symbols": 100, "gaps": 25}
    valid_keys = frozenset(default)
    min = 0
    max = 100


class FillerItemWeights(OptionCounter):
    """Relative filler weights. Score Bonus adds 100 base points to the next active
    combo, once per item. +1 Second permanently extends each career run by a second."""

    display_name = "Filler Item Weights"
    valid_keys = frozenset(("Score Bonus", "+1 Second"))
    min = 0
    default = {"Score Bonus": 50, "+1 Second": 50}


class ChallengeChecks(Toggle):
    """Include compatible challenges for the enabled skater and parks."""

    display_name = "Challenge Checks"


class ChallengeCategories(OptionCounter):
    """Include subcategories with 1. Remove a subcategory or use 0 to exclude it."""

    min = 0
    max = 1


class ComboChallenges(ChallengeCategories):
    """Combo subcategories included as AP checks."""

    display_name = "Combo Challenges"
    default = dict.fromkeys(CHALLENGE_CATEGORIES["combo_challenges"], 1)
    valid_keys = frozenset(default)


class SkaterChallenges(ChallengeCategories):
    """Skater subcategories included as AP checks.
    Only challenges for the seed's skater are included."""

    display_name = "Skater Challenges"
    default = dict.fromkeys(CHALLENGE_CATEGORIES["skater_challenges"], 1)
    valid_keys = frozenset(default)


class SkateParkChallenges(ChallengeCategories):
    """Skate Park subcategories included as AP checks."""

    display_name = "Skate Park Challenges"
    default = dict.fromkeys(CHALLENGE_CATEGORIES["skate_park_challenges"], 1)
    valid_keys = frozenset(default)


class OtherChallenges(ChallengeCategories):
    """Title and tour subcategories outside the game's challenge browser."""

    display_name = "Other Challenges"
    default = dict.fromkeys(CHALLENGE_CATEGORIES["other_challenges"], 1)
    valid_keys = frozenset(default)


class HiddenChallengeChecks(Toggle):
    """Allow supported hidden achievements to appear as AP checks when Challenge Checks is enabled."""

    display_name = "Hidden Challenge Checks"


class DisableGrindyChallenges(DefaultOnToggle):
    """Exclude tedious/boring challenges and any challenge that lists one as a subchallenge."""

    display_name = "Disable Grindy Challenges"


class ShopChecks(Toggle):
    """Shop purchases are AP locations and use shuffled AP cash items."""

    display_name = "Skate Shop Checks"


class ShopCheckCount(Range):
    """Number of AP checks in the shop."""

    display_name = "Shop Check Count"
    range_start = 1
    range_end = len(SHOP)
    default = range_end


class ShopMaxPrice(Range):
    """Maximum vanilla price of a shop check. The default excludes the $12,000 items."""

    display_name = "Shop Max Price"
    range_start = min(row["price"] for row in SHOP)
    range_end = max(row["price"] for row in SHOP)
    default = 1000


class ShopUnlockStages(Range):
    """Split the shuffled shop into this many stages.
    Each stage after the first opens with a Progressive Shop Access item."""

    display_name = "Shop Unlock Stages"
    range_start = 1
    range_end = 20
    default = 5


class CompletionGoal(Choice):
    """Objectives: complete X goals/medals
    Levels: finish all objectives in X levels
    Gold Medals: earn X gold medals
    Goal Type: finish that goal type in every active level
    Gap Hunt: check a percentage of selected gaps
    Collectibles: collect X enabled stats/symbols
    Total Checks: check X enabled locations
    Level Tour: finish X objectives in every active level
    """

    display_name = "Completion Goal"
    option_objectives = 0
    option_levels = 1
    option_gold_medals = 2
    option_goal_type = 3
    option_gap_hunt = 4
    option_collectibles = 5
    option_total_checks = 6
    option_level_tour = 7
    default = option_objectives


class RequiredObjectives(Range):
    """Number of objective/medal checks needed for the objectives goal."""

    display_name = "Required Objectives"
    range_start = 1
    range_end = 128
    default = 42


class CompletionGoalType(Choice):
    """For Goal Type victory, choose one goal to complete in each included park with standard goals.
    Scripted goals 1 through 4 are each park's unique goals in menu order."""

    display_name = "Completion Goal Type"
    option_high_score = 0
    option_pro_score = 1
    option_sick_score = 2
    option_high_combo = 3
    option_collect_skate = 4
    option_secret_tape = 5
    option_scripted_goal_1 = 6
    option_scripted_goal_2 = 7
    option_scripted_goal_3 = 8
    option_scripted_goal_4 = 9
    default = option_secret_tape


class RequiredLevels(Range):
    display_name = "Required Levels for the levels goal."
    range_start = 1
    range_end = 17
    default = 8


class RequiredGoldMedals(Range):
    display_name = "Required Gold Medals for the gold medals goal."
    range_start = 1
    range_end = 6
    default = 6


class RequiredGapPercentage(Range):
    display_name = "Required Gap Percentage for the gap hunt goal."
    range_start = 1
    range_end = 100
    default = 20


class RequiredCollectibles(Range):
    display_name = "Required Collectibles for the collectibles goal."
    range_start = 1
    range_end = 69
    default = 20


class RequiredChecks(Range):
    display_name = "Required Checks for the total checks goal."
    range_start = 1
    range_end = 4096
    default = 50


class RequiredObjectivesPerLevel(Range):
    display_name = "Required Objectives Per Level for the level tour goal."
    range_start = 1
    range_end = 10
    default = 1


@dataclass
class THPS12Options(PerGameCommonOptions):
    start_inventory_from_pool: StartInventoryPool
    skater_pool: SkaterPool
    randomize_starter_cosmetics: RandomizeStarterCosmetics
    level_pool: LevelPool
    level_pool_size: LevelPoolSize
    location_type_filter: LocationTypeFilter
    challenge_checks: ChallengeChecks
    hidden_challenge_checks: HiddenChallengeChecks
    combo_challenges: ComboChallenges
    skater_challenges: SkaterChallenges
    skate_park_challenges: SkateParkChallenges
    other_challenges: OtherChallenges
    disable_grindy_challenges: DisableGrindyChallenges
    shop_checks: ShopChecks
    shop_check_count: ShopCheckCount
    shop_max_price: ShopMaxPrice
    shop_unlock_stages: ShopUnlockStages
    filler_item_weights: FillerItemWeights
    completion_goal: CompletionGoal
    completion_goal_type: CompletionGoalType
    required_objectives: RequiredObjectives
    required_levels: RequiredLevels
    required_gold_medals: RequiredGoldMedals
    required_gap_percentage: RequiredGapPercentage
    required_collectibles: RequiredCollectibles
    required_checks: RequiredChecks
    required_objectives_per_level: RequiredObjectivesPerLevel


option_groups = [
    OptionGroup(
        "Game Configuration",
        [SkaterPool, RandomizeStarterCosmetics, LevelPool, LevelPoolSize],
    ),
    OptionGroup(
        "Locations",
        [
            LocationTypeFilter,
            ShopChecks,
            ShopCheckCount,
            ShopMaxPrice,
            ShopUnlockStages,
        ],
    ),
    OptionGroup(
        "Challenges",
        [
            ChallengeChecks,
            ComboChallenges,
            SkaterChallenges,
            SkateParkChallenges,
            OtherChallenges,
            HiddenChallengeChecks,
            DisableGrindyChallenges,
        ],
    ),
    OptionGroup("Items", [FillerItemWeights]),
    OptionGroup(
        "Victory",
        [
            CompletionGoal,
            CompletionGoalType,
            RequiredObjectives,
            RequiredLevels,
            RequiredGoldMedals,
            RequiredGapPercentage,
            RequiredCollectibles,
            RequiredChecks,
            RequiredObjectivesPerLevel,
        ],
    ),
]
