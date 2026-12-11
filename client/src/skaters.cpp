#include "thps12/skaters.hpp"
#include "skater_catalog.hpp"
#include "thps12/api.h"
#include "thps12/commerce.hpp"
#include "thps12/console.hpp"
#include "thps12/state.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <optional>
#include <random>
#include <set>
#include <string_view>

namespace thps12::skaters {
namespace {
const unreal::Names *names = nullptr;
Address objects = 0, system = 0;
Address custom_slot = 0;
std::uint64_t custom_slot_tag = 0;
Json::Value profile;
Event event = nullptr;
Diagnostic diagnostic = nullptr;
SaveReady save_ready = nullptr;
ApplyPiece apply_piece = nullptr;
void (*free_memory)(void *) = nullptr;
constexpr auto custom_tag = "Skaters.CreateASkater";
constexpr std::uint8_t custom_style = 3;
constexpr auto frontend_world = "/Game/Environments/UI/FrontEnd/FrontEnd.FrontEnd";
constexpr auto frontend_controller = "BP_FrontEndUIController_C";
constexpr std::size_t first_custom_function = 10;
constexpr std::size_t get_profile_function = 13;
constexpr std::size_t set_stat_function = 21;
constexpr auto native_stats_offset = 0x58, native_stats_free_offset = 0x8c,
               spent_stats_offset = 0x108;
constexpr const char *paths[] = {
    "/Script/Base.SkaterSystem.GetSkaterSystem",
    "/Script/Base.SkaterSystem.GetSelectedSkater",
    "/Script/Base.SkaterSystem.SetSelectedSkater",
    "/Script/Base.SkaterSystem.GetSkaterInfo",
    "/Script/Base.SkaterInfo.GetSkaterGameplayTag",
    "/Script/Base.SkaterInfo.GetStyle",
    "/Script/Base.AlcatrazFunctionLibrary.GetPrimaryLocalPlayerController",
    "/Script/Engine.PlayerController.GetHUD",
    "/Script/VVUI.VVUIHUD.GetUIController",
    "/Game/UI/Blueprints/UIControllers/"
    "BP_FrontEndUIController.BP_FrontEndUIController_C."
    "RefreshSelectedSkaterModel",
    "/Script/Base.SkaterInfo.GetIsValidSkater",
    "/Script/Base.CustomSkaterInfo.SetStyle",
    "/Script/Base.CustomSkaterInfo.SetStatsToStyleDefaults",
    "/Script/Base.AlcatrazPlayerProfile.GetPlayerProfile",
    "/Script/Base.ModularSkaterTemplate.GetPieces",
    "/Script/Base.SkaterSystem.UpdateModularPieces",
    "/Script/Base.CustomSkaterInfo.SetVoiceTag",
    "/Script/Base.SkaterSystem.ValidateCustomSkater",
    "/Script/Base.AlcatrazPlayerProfile.MarkSaveDirty",
    "/Script/Engine.KismetTextLibrary.Conv_StringToText",
    "/Script/Base.CustomSkaterInfo.SetDisplayName",
    "/Script/Base.SkaterInfo.SetStatValue",
    "/Script/Base.GlobalModularSkaterData.BP_GetGlobalModularSkaterData"};
std::array<Address, std::size(paths)> functions{};
Address template_pieces_property = 0, converted_name_property = 0;
constexpr auto starter_template =
    "/Game/Shared/Characters/data/CASTemplates/"
    "MSPT_CAS_Head_01_Starting_Skater.MSPT_CAS_Head_01_Starting_Skater";
bool active = false, verified = false, selected = false;
Address hidden_preview = 0, hide_preview_function = 0;
int hidden_preview_index = -1;
using StatValues = std::array<std::uint8_t, skater_stat_names.size()>;
StatValues starting_stats{};
Address stat_skater = 0;
int stat_skater_index = -1;
std::optional<StatValues> pending_stats;
std::string wanted;
bool listing_special_tags = false;
std::chrono::steady_clock::time_point previous{};

using unreal::live;

bool resolve() {
  const bool custom = wanted == custom_tag;
  const auto function_count = custom ? functions.size() : first_custom_function;
  for (std::size_t i = 0; i < functions.size(); ++i) {
    if (i >= function_count &&
        !(starting_stats.front() && (i == get_profile_function || i == set_stat_function)))
      continue;
    functions[i] = names->find(objects, paths[i]);
    const auto &expected = profile["reflected_contracts"][paths[i]];
    if (!functions[i] || !expected.isObject() ||
        unreal::read<std::uint16_t>(functions[i] + 0x9e) != expected["parms_size"].asUInt() ||
        unreal::read<std::uint16_t>(functions[i] + 0xa0) != expected["return_offset"].asUInt() ||
        (expected.isMember("script_size") &&
         unreal::read<std::uint32_t>(functions[i] + 0x60) != expected["script_size"].asUInt()))
      return false;
    for (const auto &parm : expected["parameters"].getMemberNames()) {
      const auto field = names->find(objects, std::string(paths[i]) + "." + parm);
      if (!field ||
          unreal::read<std::uint32_t>(field + 0x44) != expected["parameters"][parm].asUInt())
        return false;
    }
  }
  constexpr const char *properties[] = {
      "/Game/UI/Blueprints/UIControllers/"
      "BP_FrontEndUIController.BP_FrontEndUIController_C.SelectSkaterPawn",
      "/Game/Environments/UI/FrontEnd/"
      "BP_SelectSkaterPawn.BP_SelectSkaterPawn_C.ModularSkater",
      "/Script/Base.ModularSkaterComponent.SkaterTag",
      "/Script/Base.SkaterSystem.SkaterInfos",
      "/Script/Base.SkaterSystem.SkaterInfos.SkaterInfos",
      "/Script/Base.ModularSkaterTemplate.VoiceTag",
      "/Script/Base.ModularSkaterTemplate.GetPieces.OutPieces",
      "/Script/Base.ModularSkaterTemplate.GetPieces.OutPieces.OutPieces",
      "/Script/Engine.KismetTextLibrary.Conv_StringToText.ReturnValue",
      "/Script/Base.GlobalModularSkaterData.AppropriateRandomizationTags",
      "/Script/Base.GlobalModularSkaterData.SoakRandomizationTags",
      "/Script/Base.GlobalModularSkaterData.ModularTagMakeup",
      "/Script/Base.GlobalModularSkaterData.ModularTagSkinColor",
      "/Script/Base.GlobalModularSkaterData.ModularTagHead",
      "/Script/Base.GlobalModularSkaterData.BodyTypeTagRoot",
      "/Script/Base.GlobalModularSkaterData.ModularTagWrist",
      "/Script/Base.GlobalModularSkaterData.ModularTagGlasses",
      "/Script/Base.ModularSkaterPiece.BodyTypeTag",
      "/Script/Base.ModularSkaterPiece.SlotTag",
      "/Script/Base.SkaterInfoAppliedModularPiece.AppliedColors",
      "/Script/Base.GlobalModularSkaterData.ValidModularPieceBuckets",
      "/Script/Base.ModularSkaterPieceBucket.Pieces",
      "/Script/Base.ModularSkaterPiece.RequiredRewards",
      "/Script/Base.ModularSkaterPiece.SkaterTags",
      "/Script/Base.GlobalModularSkaterData.ModularTagBoardMaterial"};
  const auto property_count = custom ? std::size(properties) : 3;
  for (std::size_t i = 0; i < property_count; ++i) {
    const auto path = properties[i];
    const auto property = names->find(objects, path);
    const auto &expected = profile["ui_properties"][path];
    if (!property || !expected.isObject() ||
        unreal::read<std::uint32_t>(property + 0x44) != expected["offset"].asUInt() ||
        unreal::read<std::int32_t>(property + 0x34) != expected["size"].asInt())
      return false;
    if (i == 6)
      template_pieces_property = property;
    if (i == 8)
      converted_name_property = property;
  }
  const auto tag = names->find(objects, "/Script/Base.SkaterInfoData.SkaterGameplayTag");
  return tag && unreal::read<std::uint32_t>(tag + 0x44) == 0x30 &&
         unreal::read<std::int32_t>(tag + 0x34) == 8;
}

std::uint8_t set_stat(Address world, Address info, std::uint8_t stat, std::uint8_t value) {
  struct SetStat {
    Address world;
    std::uint8_t stat, value, result;
  } params{world, stat, value, 0};

  event(reinterpret_cast<void *>(info), reinterpret_cast<void *>(functions[set_stat_function]),
        &params);
  return params.result;
}

std::optional<StatValues> rebase_stats(const StatValues &native, int spent) {
  if (spent < 0 || spent > 50)
    return {};
  int current_spent = 0, vanilla_spent = 0;
  for (std::size_t i = 0; i < native.size(); ++i) {
    current_spent += native[i] - starting_stats[i];
    vanilla_spent += native[i] - 10;
  }
  if (current_spent == spent &&
      std::equal(native.begin(), native.end(), starting_stats.begin(),
                 [](auto value, auto base) { return value >= base && value <= 10; }))
    return native;
  if (vanilla_spent != spent)
    return {};
  auto rebased = starting_stats;
  for (std::size_t i = 0; i < native.size(); ++i) {
    // Save/Loading adds the saved upgrades to the default before we have the AP data
    const int upgraded = starting_stats[i] + native[i] - 10;
    if (native[i] < 10 || upgraded > 10)
      return {};
    rebased[i] = static_cast<std::uint8_t>(upgraded);
  }
  return rebased;
}

std::optional<StatValues> read_secret_stats(Address info) {
  // stat map stores one byte each for the stat and its uncapped value
  struct Entry {
    std::uint8_t stat, value;
    std::uint8_t padding[10];
  };

  const auto size = unreal::read<int>(info + native_stats_offset + sizeof(Address));
  const auto free = unreal::read<int>(info + native_stats_free_offset);
  StatValues values{};
  if (size == free && unreal::read<int>(info + spent_stats_offset) == 0) {
    values.fill(10);
    return values;
  }
  std::array<Entry, skater_stat_names.size()> entries{};
  if (free || size != static_cast<int>(entries.size()) ||
      !unreal::copy(unreal::read<Address>(info + native_stats_offset), entries.data(),
                    sizeof entries))
    return {};
  for (const auto &entry : entries) {
    if (entry.stat >= values.size() || values[entry.stat] || !entry.value)
      return {};
    values[entry.stat] = entry.value;
  }
  return values;
}

bool apply_secret_stats(Address world, Address info) {
  const auto index = unreal::object_index(info);
  if (stat_skater != info || stat_skater_index != index)
    pending_stats.reset();
  if (!pending_stats) {
    const auto native = read_secret_stats(info);
    if (!native)
      return false;
    const auto rebased = rebase_stats(*native, unreal::read<int>(info + spent_stats_offset));
    if (!rebased)
      return false;
    if (*native == *rebased) {
      stat_skater = info;
      stat_skater_index = index;
      return true;
    }

    struct GetProfile {
      Address world, result;
    } player{world, 0};

    event(reinterpret_cast<void *>(world),
          reinterpret_cast<void *>(functions[get_profile_function]), &player);
    if (!names->is_a(player.result, "AlcatrazPlayerProfile") || !save_ready ||
        !save_ready(reinterpret_cast<void *>(player.result)))
      return false;
    pending_stats = rebased;
  }
  stat_skater = info;
  stat_skater_index = index;
  for (std::uint8_t stat = 0; stat < pending_stats->size(); ++stat)
    if (set_stat(world, info, stat, (*pending_stats)[stat]) != (*pending_stats)[stat])
      return false;
  pending_stats.reset();
  if (diagnostic)
    diagnostic("seed_skater_stats_applied", wanted);
  return true;
}

std::string tag_name(std::uint64_t tag) {
  return names->name(static_cast<std::uint32_t>(tag), static_cast<std::uint32_t>(tag >> 32));
}

bool known(const std::string &tag) {
  for (const auto &skater : profile["skaters"])
    if (skater["tag"].asString() == tag)
      return true;
  return false;
}

std::string info_tag(void *object) {
  const auto address = reinterpret_cast<Address>(object);
  if (!verified || !live(address) || !names->is_a(address, "ProSkaterInfo"))
    return {};
  std::uint64_t tag = 0;
  event(object, reinterpret_cast<void *>(functions[4]), &tag);
  return tag_name(tag);
}

std::uint64_t current() {
  std::array<unsigned char, 12> params{};
  event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[1]), params.data());
  std::uint64_t tag = 0;
  std::memcpy(&tag, params.data() + 4, 8);
  return tag;
}

void bind_custom_slot() {
  struct SkaterInfos {
    Address data;
    int size, capacity;
  };

  const auto infos = unreal::read<SkaterInfos>(system + 0x188);
  custom_slot = 0;
  custom_slot_tag = 0;
  if (!infos.data || infos.size < 1 || infos.size > infos.capacity || infos.capacity > 128)
    return;
  for (int i = 0; i < infos.size; ++i) {
    const auto info = unreal::read<Address>(infos.data + i * sizeof(Address));
    if (!live(info) || !names->is_a(info, "CustomSkaterInfo"))
      continue;
    std::uint64_t tag = 0;
    event(reinterpret_cast<void *>(info), reinterpret_cast<void *>(functions[4]), &tag);
    if (!tag)
      return;
    custom_slot = info;
    custom_slot_tag = tag;
    return;
  }
}

struct Pieces {
  Address data;
  int count, capacity;
};

struct alignas(8) AppliedPiece {
  std::array<unsigned char, 104> bytes;
};

static_assert(sizeof(AppliedPiece) == 104);

bool roll_appearance(Address world, Pieces existing = {}, int skin_index = -1) {
  if (!apply_piece || !free_memory)
    return false;
  Address data = 0;
  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[22]), &data);
  if (!names->is_a(data, "GlobalModularSkaterData"))
    return false;
  const auto head = unreal::read<std::uint64_t>(data + 0xdc);
  const auto makeup = unreal::read<std::uint64_t>(data + 0x16c);
  const auto body_root = unreal::read<std::uint64_t>(data + 0x288);
  const auto skin = unreal::read<std::uint64_t>(data + 0x174);
  const auto board_material = unreal::read<std::uint64_t>(data + 0xf4);
  if (!head || !makeup || !body_root || !skin || !board_material)
    return false;
  const bool seeded = skin_index < 0 && thps12_ap_starter_piece("Head") != 0;
  constexpr std::string_view slot_prefix = "ModularSkater.Parts.";

  const auto buckets = unreal::read<Pieces>(data + 0x90);
  if (!buckets.data || buckets.count <= 0 || buckets.count > buckets.capacity ||
      buckets.capacity > 512)
    return false;
  std::map<std::uint64_t, std::vector<Address>> options;
  for (int i = 0; i < buckets.count; ++i) {
    const auto bucket = unreal::read<Address>(buckets.data + i * sizeof(Address));
    if (!names->is_a(bucket, "ModularSkaterPieceBucket"))
      continue;
    const auto entries = unreal::read<Pieces>(bucket + 0x38);
    if (!entries.data || entries.count < 0 || entries.count > entries.capacity ||
        entries.capacity > 8192)
      continue;
    for (int j = 0; j < entries.count; ++j) {
      const auto piece = unreal::read<Address>(entries.data + j * sizeof(Address));
      if (!names->is_a(piece, "ModularSkaterPiece"))
        continue;
      const auto slot = unreal::read<std::uint64_t>(piece + 0xd0);
      if (seeded) {
        const auto label = tag_name(slot);
        if (label.compare(0, slot_prefix.size(), slot_prefix) != 0)
          continue;
        const auto selected_piece = thps12_ap_starter_piece(label.c_str() + slot_prefix.size());
        if (!selected_piece || selected_piece != unreal::read<std::uint32_t>(piece + 0x38))
          continue;
      } else if (unreal::read<int>(piece + 0x118) != 0)
        continue;
      const auto tags = unreal::read<Pieces>(piece + 0x70);
      if (!slot || slot == makeup || (tags.count && !tags.data) || tags.count < 0 ||
          tags.count > tags.capacity || tags.capacity > 64)
        continue;
      bool compatible = tags.count == 0;
      for (int k = 0; k < tags.count; ++k) {
        const auto label =
            tag_name(unreal::read<std::uint64_t>(tags.data + k * sizeof(std::uint64_t)));
        compatible |= label == custom_tag || label == "Skaters";
      }
      if (!compatible)
        continue;
      const auto asset = names->object_name(piece);
      if (slot == head && asset.rfind("MSP_CAS_Head_", 0) != 0)
        continue;
      if (slot == skin && asset.rfind("MSP_CAS_Skin_", 0) != 0)
        continue;
      if (slot == board_material && asset != "MSP_DefaultBoardMaterial")
        continue;
      options[slot].push_back(piece);
    }
  }

  std::array<AppliedPiece, 64> outfit{};
  Pieces pieces{reinterpret_cast<Address>(outfit.data()), 0, static_cast<int>(outfit.size())};

  struct Release {
    Pieces &pieces;

    ~Release() {
      for (int i = 0; i < pieces.count; ++i) {
        const auto entry = pieces.data + i * sizeof(AppliedPiece);
        for (const auto offset : {0x10, 0x28, 0x58})
          if (const auto memory = unreal::read<Address>(entry + offset))
            free_memory(reinterpret_cast<void *>(memory));
      }
    }
  } release{pieces};

  std::mt19937 random(std::random_device{}());
  constexpr std::array<std::array<float, 4>, 6> hair_colors{{{0.018f, 0.012f, 0.008f, 1.f},
                                                             {0.085f, 0.038f, 0.017f, 1.f},
                                                             {0.33f, 0.10f, 0.035f, 1.f},
                                                             {0.82f, 0.62f, 0.29f, 1.f},
                                                             {0.53f, 0.48f, 0.43f, 1.f},
                                                             {0.10f, 0.27f, 0.62f, 1.f}}};
  const auto &hair_color =
      hair_colors[std::uniform_int_distribution<std::size_t>(0, hair_colors.size() - 1)(random)];
  auto body = body_root;
  std::set<std::uint64_t> slots;
  const auto roll = [&](std::uint64_t slot) {
    if (!slot || slot == makeup || !slots.insert(slot).second || pieces.count == pieces.capacity)
      return;
    std::vector<Address> compatible;
    for (auto piece : options[slot]) {
      const auto type = unreal::read<std::uint64_t>(piece + 0xd8);
      if (!type || type == body_root || body == body_root || type == body)
        compatible.push_back(piece);
    }
    if (compatible.empty())
      return;
    const auto piece =
        compatible[std::uniform_int_distribution<std::size_t>(0, compatible.size() - 1)(random)];
    auto &applied = outfit[pieces.count++];
    apply_piece(system, &applied, world, piece);
    if (slot == head)
      body = unreal::read<std::uint64_t>(piece + 0xd8);
    const auto slot_name = tag_name(slot);
    if (slot_name != "ModularSkater.Parts.HairStyle" &&
        slot_name != "ModularSkater.Parts.FacialHair")
      return;
    auto colors = unreal::read<Pieces>(reinterpret_cast<Address>(&applied) + 0x10);
    constexpr int count = 3;
    auto *tint = unreal::allocate_array_data(count * sizeof hair_color);
    if (!tint)
      return;
    if (colors.data)
      free_memory(reinterpret_cast<void *>(colors.data));
    auto *entries = static_cast<std::array<float, 4> *>(tint);
    std::fill_n(entries, count, hair_color);
    colors = {reinterpret_cast<Address>(tint), count, count};
    std::memcpy(applied.bytes.data() + 0x10, &colors, sizeof colors);
  };
  if (skin_index >= 0) {
    std::array<AppliedPiece, 64> repaired{};
    if (!unreal::copy(existing.data, repaired.data(), existing.count * sizeof(AppliedPiece)))
      return false;
    for (int i = 0; i < existing.count && body == body_root; ++i) {
      std::int32_t id;
      std::memcpy(&id, repaired[i].bytes.data(), sizeof id);
      for (const auto piece : options[head]) {
        if (unreal::read<std::int32_t>(piece + 0x38) != id)
          continue;
        body = unreal::read<std::uint64_t>(piece + 0xd8);
        break;
      }
    }
    if (!body || body == body_root)
      return false;
    roll(skin);
    if (!pieces.count)
      return false;
    repaired[skin_index] = outfit[0];
    // updating the outfit can free the old entries before copying their replacements over
    std::array<std::array<std::vector<unsigned char>, 3>, 64> buffers;
    constexpr std::array offsets{0x10, 0x28, 0x58};
    for (int i = 0; i < existing.count; ++i) {
      if (i == skin_index)
        continue;
      for (std::size_t field = 0; field < offsets.size(); ++field) {
        auto *header = repaired[i].bytes.data() + offsets[field];
        Pieces source{};
        std::memcpy(&source, header, sizeof source);
        if (source.count < 0 || source.count > source.capacity || source.capacity > 4096)
          return false;
        auto &buffer = buffers[i][field];
        buffer.resize(source.count * (field == 2 ? sizeof(wchar_t) : 16));
        if (!buffer.empty() && !unreal::copy(source.data, buffer.data(), buffer.size()))
          return false;
        source.data = buffer.empty() ? 0 : reinterpret_cast<Address>(buffer.data());
        source.capacity = source.count;
        std::memcpy(header, &source, sizeof source);
      }
    }

    struct UpdatePieces {
      std::uint64_t tag;
      Pieces pieces;
    } appearance{custom_slot_tag,
                 {reinterpret_cast<Address>(repaired.data()), existing.count, existing.count}};

    event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[15]), &appearance);
    if (diagnostic)
      diagnostic("starter_skin_repaired", tag_name(custom_slot_tag));
    return true;
  }
  roll(head);
  if (!pieces.count || !body)
    return false;
  const auto before_skin = pieces.count;
  roll(skin);
  if (pieces.count == before_skin)
    return false;
  if (seeded) {
    for (const auto &[slot, candidates] : options)
      roll(slot);
    if (static_cast<unsigned>(pieces.count) != thps12_ap_starter_piece(nullptr))
      return false;
  }
  // adds optional accessories and tattoos to its normal starter slots
  for (const auto offset : {0x1e8, 0x228}) {
    const auto tags = unreal::read<Pieces>(data + offset);
    if (!tags.data || tags.count < 0 || tags.count > tags.capacity || tags.capacity > 64)
      return false;
    for (int i = 0; i < tags.count; ++i)
      roll(unreal::read<std::uint64_t>(tags.data + i * sizeof(std::uint64_t)));
  }
  roll(unreal::read<std::uint64_t>(data + 0x134));
  roll(unreal::read<std::uint64_t>(data + 0x1bc));
  // vanilla requires the deck material even though neither randomization list includes it
  roll(board_material);
  if (pieces.count < 6)
    return false;

  struct UpdatePieces {
    std::uint64_t tag;
    Pieces pieces;
  } appearance{custom_slot_tag, pieces};

  event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[15]), &appearance);
  if (diagnostic)
    diagnostic("starter_appearance_rolled", std::to_string(pieces.count) + " pieces");
  return true;
}

void repair_preview_skin(Address world) {
  const auto existing = unreal::read<Pieces>(custom_slot + 0x48);
  if (!existing.data || existing.count <= 0 || existing.count > existing.capacity ||
      existing.count > 64)
    return;
  for (int i = 0; i < existing.count; ++i) {
    const auto path =
        tag_name(unreal::read<std::uint64_t>(existing.data + i * sizeof(AppliedPiece) + 0x50));
    if (path.find(".MSP_Mannequin_Skin") == std::string::npos)
      continue;

    struct GetProfile {
      Address world, result;
    } player{world, 0};

    event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[13]), &player);
    if (names->is_a(player.result, "AlcatrazPlayerProfile") && save_ready &&
        save_ready(reinterpret_cast<void *>(player.result)) && roll_appearance(world, existing, i))
      event(reinterpret_cast<void *>(player.result), reinterpret_cast<void *>(functions[18]),
            nullptr);
    return;
  }
}

bool create_starter(Address world, Address skater_template) {
  if (!commerce::starter_rewards_ready(world))
    return false;

  struct GetProfile {
    Address world, result;
  } player{world, 0};

  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[13]), &player);
  if (!names->is_a(player.result, "AlcatrazPlayerProfile") || !save_ready ||
      !save_ready(reinterpret_cast<void *>(player.result)))
    return false;
  if (!names->is_a(skater_template, "ModularSkaterTemplate"))
    return false;

  struct GetPieces {
    Address world;
    Pieces pieces;
  } outfit{world, {}};

  event(reinterpret_cast<void *>(skater_template), reinterpret_cast<void *>(functions[14]),
        &outfit);

  struct ReleasePieces {
    Pieces &pieces;

    ~ReleasePieces() { unreal::release_array_value(template_pieces_property, &pieces); }
  } release{outfit.pieces};

  if (!outfit.pieces.data || outfit.pieces.count <= 0 ||
      outfit.pieces.count > outfit.pieces.capacity || outfit.pieces.capacity > 128)
    return false;

  struct Validate {
    Address skater;
    std::uint8_t result;
  } validate{custom_slot, 0};

  const bool rolled = roll_appearance(world);
  if (!rolled && thps12_ap_starter_piece("Head"))
    return false;
  if (rolled)
    event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[17]), &validate);
  if (!validate.result) {
    if (diagnostic)
      diagnostic("starter_appearance_fallback",
                 rolled ? "Vanilla rejected the rolled outfit" : "No compatible appearance roll");

    struct UpdatePieces {
      std::uint64_t tag;
      Pieces pieces;
    } appearance{custom_slot_tag, outfit.pieces};

    event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[15]), &appearance);
  }

  struct SetVoice {
    Address world;
    std::uint64_t tag;
  } voice{world, unreal::read<std::uint64_t>(skater_template + 0x90)};

  event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[16]), &voice);
  if (!validate.result)
    event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[17]), &validate);
  if (!validate.result)
    return false;

  constexpr wchar_t name[] = L"Custom Skater";

  struct ConvertName {
    const wchar_t *data;
    int count, capacity;
    std::array<std::uint64_t, 3> text;
  } display{name, std::size(name), std::size(name), {}};

  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[19]), &display);

  struct SetName {
    Address world;
    std::array<std::uint64_t, 3> text;
  } set_name{world, display.text};

  event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[20]), &set_name);
  unreal::release_text_value(converted_name_property, display.text.data());
  std::array<unsigned char, 9> style{};
  std::memcpy(style.data(), &world, sizeof world);
  style[8] = custom_style;
  event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[11]),
        style.data());
  event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[12]), &world);
  for (std::uint8_t stat = 0; stat < starting_stats.size() && starting_stats[stat]; ++stat)
    set_stat(world, custom_slot, stat, starting_stats[stat]);
  event(reinterpret_cast<void *>(player.result), reinterpret_cast<void *>(functions[18]), nullptr);
  if (diagnostic)
    diagnostic("starter_skater_created", tag_name(custom_slot_tag));
  return true;
}

Address preview_controller(Address world) {
  if (!functions[6] || !functions[7] || !functions[8])
    return 0;

  struct Controller {
    Address world, result;
  } player{world, 0};

  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[6]), &player);
  if (!names->is_a(player.result, "PlayerController"))
    return 0;
  Address hud = 0;
  event(reinterpret_cast<void *>(player.result), reinterpret_cast<void *>(functions[7]), &hud);
  if (!names->is_a(hud, "VVUIHUD"))
    return 0;
  Address ui = 0;
  event(reinterpret_cast<void *>(hud), reinterpret_cast<void *>(functions[8]), &ui);
  return names->is_a(ui, frontend_controller) ? ui : 0;
}

Address preview_pawn(Address ui) {
  const auto pawn = unreal::read<Address>(
      ui + profile["ui_properties"]
                  ["/Game/UI/Blueprints/UIControllers/"
                   "BP_FrontEndUIController.BP_FrontEndUIController_C.SelectSkaterPawn"]["offset"]
                      .asUInt());
  return names->is_a(pawn, "BP_SelectSkaterPawn_C") ? pawn : 0;
}

bool refresh_preview(Address world, std::uint64_t target) {
  if (!names->is_a(functions[9], "Function")) {
    verified = false;
    return false;
  }
  const auto ui = preview_controller(world);
  const auto pawn = preview_pawn(ui);
  if (!pawn)
    return false;
  const auto model = unreal::read<Address>(
      pawn +
      profile["ui_properties"]["/Game/Environments/UI/FrontEnd/"
                               "BP_SelectSkaterPawn.BP_SelectSkaterPawn_C.ModularSkater"]["offset"]
          .asUInt());
  if (!names->is_a(model, "ModularSkaterComponent"))
    return false;
  const auto tag_offset =
      profile["ui_properties"]["/Script/Base.ModularSkaterComponent.SkaterTag"]["offset"].asUInt();
  if (unreal::read<std::uint64_t>(model + tag_offset) != target) {
    std::array<unsigned char, 9> params{};
    std::memcpy(params.data(), &target, sizeof target);
    // selection can happen before the menu binds the preview. refresh both the model and name together.
    event(reinterpret_cast<void *>(ui), reinterpret_cast<void *>(functions[9]), params.data());
    if (diagnostic)
      diagnostic("skater_preview_refreshed", tag_name(target));
  }
  return names->is_a(model, "ModularSkaterComponent") &&
         unreal::read<std::uint64_t>(model + tag_offset) == target;
}
} // namespace

void initialize(const unreal::Names *lookup, Address array, const Json::Value &build, Event invoke,
                Diagnostic trace, SaveReady ready, ApplyPiece apply, void (*release)(void *)) {
  names = lookup;
  objects = array;
  profile = build;
  event = invoke;
  diagnostic = trace;
  save_ready = ready;
  apply_piece = apply;
  free_memory = release;
}

void guard_starter_preview(bool isolated, Address world, Address controller) {
  const bool pending =
      isolated && thps12_ap_starter_piece("Head") && (!selected || wanted != custom_tag);
  if (!pending && !hidden_preview)
    return;
  if (!world || names->path(world) != frontend_world)
    return;
  if (hidden_preview && (!names->is_a(hidden_preview, "BP_SelectSkaterPawn_C") ||
                         unreal::object_index(hidden_preview) != hidden_preview_index))
    hidden_preview = 0;
  if (!hide_preview_function) {
    const auto fn = names->find(objects, "/Script/Engine.Actor.SetActorHiddenInGame");
    const auto hidden = names->find(objects, "/Script/Engine.Actor.bHidden");
    const auto pawn_property =
        names->find(objects, "/Game/UI/Blueprints/UIControllers/"
                             "BP_FrontEndUIController.BP_FrontEndUIController_C.SelectSkaterPawn");
    const auto rebuilding =
        names->find(objects, "/Game/Environments/UI/FrontEnd/"
                             "BP_SelectSkaterPawn.BP_SelectSkaterPawn_C.bRebuilding");
    if (!fn || unreal::read<std::uint16_t>(fn + 0x9e) != 1 ||
        unreal::read<std::uint16_t>(fn + 0xa0) != 65535 ||
        unreal::read<unsigned>(hidden + 0x44) != 0x58 ||
        unreal::read<unsigned>(hidden + 0x70) != 0x01010001 ||
        unreal::read<unsigned>(pawn_property + 0x44) != 0x480 ||
        unreal::read<unsigned>(rebuilding + 0x44) != 0x2e1)
      return;
    hide_preview_function = fn;
  }
  if (controller && !names->is_a(controller, frontend_controller))
    return;
  const auto pawn =
      pending ? preview_pawn(controller ? controller : preview_controller(world)) : hidden_preview;
  if (!pawn)
    return;
  const bool hidden = (unreal::read<std::uint8_t>(pawn + 0x58) & 1) != 0;
  if (pending) {
    if (hidden)
      return;
    hidden_preview = pawn;
    hidden_preview_index = unreal::object_index(pawn);
  } else {
    if (unreal::read<std::uint8_t>(pawn + 0x2e1))
      return;
    hidden_preview = 0;
    if (!hidden)
      return;
  }
  std::uint8_t hide = pending;
  event(reinterpret_cast<void *>(pawn), reinterpret_cast<void *>(hide_preview_function), &hide);
  if (diagnostic)
    diagnostic(pending ? "starter_preview_hidden" : "starter_preview_shown", "");
}

void tick(bool isolated, Address world, bool session_current) {
  if (!isolated) {
    active = selected = false;
    wanted.clear();
    starting_stats.fill(0);
    system = custom_slot = stat_skater = 0;
    custom_slot_tag = 0;
    pending_stats.reset();
    return;
  }
  if (!thps12_ap_ready())
    return;
  const std::string tag = thps12_ap_skater();
  if (tag.empty()) {
    selected = false;
    return;
  }
  StatValues stats{};
  for (std::uint8_t stat = 0; stat < stats.size(); ++stat)
    stats[stat] = thps12_ap_starting_stat(stat);
  if (tag != wanted || stats != starting_stats) {
    wanted = tag;
    starting_stats = stats;
    verified = selected = false;
    custom_slot = stat_skater = 0;
    custom_slot_tag = 0;
    pending_stats.reset();
    previous = {};
  }
  const auto now = std::chrono::steady_clock::now();
  if (now - previous < std::chrono::seconds(1))
    return;
  previous = now;
  if (!verified)
    verified = resolve();
  if (!verified || !world)
    return;
  active = true;

  struct Get {
    Address context, result;
  } get{world, 0};

  event(reinterpret_cast<void *>(world), reinterpret_cast<void *>(functions[0]), &get);
  if (!live(get.result) || !names->is_a(get.result, "SkaterSystem")) {
    system = 0;
    selected = false;
    return;
  }
  system = get.result;
  for (const auto &skater : profile["skaters"])
    if (skater["tag"].asString() == wanted) {
      struct Info {
        std::uint64_t tag;
        Address result;
      } info{};

      std::uint64_t target = 0;
      const bool custom = wanted == custom_tag;
      const bool frontend = names->path(world) == frontend_world;
      if (custom) {
        bind_custom_slot();
        if (!custom_slot_tag) {
          selected = false;
          return;
        }
        std::uint8_t valid = 0;
        event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[10]),
              &valid);
        if (!valid && frontend && session_current &&
            create_starter(world, names->find(objects, starter_template)))
          event(reinterpret_cast<void *>(custom_slot), reinterpret_cast<void *>(functions[10]),
                &valid);
        if (!valid) {
          selected = false;
          return;
        }
        if (frontend && session_current)
          repair_preview_skin(world);
        target = custom_slot_tag;
        info.result = custom_slot;
      } else {
        const auto data = names->find(objects, skater["asset"].asString());
        if (!live(data) || !names->is_a(data, "SkaterInfoData"))
          return;
        target = unreal::read<std::uint64_t>(data + 0x30);
        if (tag_name(target) != wanted)
          return;
        info.tag = target;
        event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[3]), &info);
        if (!live(info.result) || !names->is_a(info.result, "ProSkaterInfo"))
          return;
        if (starting_stats.front() &&
            (!session_current || !apply_secret_stats(world, info.result))) {
          selected = false;
          return;
        }
      }
      std::uint8_t style = 0;
      event(reinterpret_cast<void *>(info.result), reinterpret_cast<void *>(functions[5]), &style);
      if (custom && frontend && style != custom_style) {
        std::array<unsigned char, 9> params{};
        std::memcpy(params.data(), &world, sizeof world);
        params[8] = custom_style;
        event(reinterpret_cast<void *>(info.result), reinterpret_cast<void *>(functions[11]),
              params.data());
        event(reinterpret_cast<void *>(info.result), reinterpret_cast<void *>(functions[12]),
              &world);
        event(reinterpret_cast<void *>(info.result), reinterpret_cast<void *>(functions[5]),
              &style);
      }
      if (style != skater["native_style"].asUInt()) {
        selected = false;
        return;
      }
      const bool change = current() != target;
      if (change && frontend) {
        std::array<unsigned char, 12> params{};
        std::memcpy(params.data() + 4, &target, 8);
        event(reinterpret_cast<void *>(system), reinterpret_cast<void *>(functions[2]),
              params.data());
      }
      bool matched = current() == target;
      if (matched && frontend)
        matched = refresh_preview(world, target);
      if (matched && !selected) {
        const auto text =
            "Seed skater: " + skater["name"].asString() + " (" + skater["style"].asString() + ")";
        console::notify(text);
        if (diagnostic)
          diagnostic("seed_skater_selected", text);
      }
      selected = matched;
      return;
    }
  selected = false;
}

bool matches() {
  return active && verified && selected;
}

bool custom_ready() {
  return wanted == custom_tag && matches();
}

std::uint8_t default_stat(void *info, std::uint8_t stat, DefaultStat original) {
  const auto address = reinterpret_cast<Address>(info);
  if (active && stat < starting_stats.size() && address) {
    if (address == stat_skater && unreal::object_index(address) == stat_skater_index)
      return starting_stats[stat];
    if (wanted != custom_tag || address != custom_slot)
      return original(info, stat);
    if (starting_stats[stat])
      return starting_stats[stat];
    static const auto starting = parse_json(skater_stats_json)["createaskater"];
    return static_cast<std::uint8_t>(starting[skater_stat_names[stat]].asUInt());
  }
  return original(info, stat);
}

bool matches_native_tag(std::uint64_t tag) {
  return !wanted.empty() &&
         (wanted == custom_tag ? tag && tag == custom_slot_tag : tag_name(tag) == wanted);
}

bool available(void *object, void *context, Query original) {
  if (active && thps12_ap_ready()) {
    const auto tag = info_tag(object);
    if (known(tag))
      return tag == wanted || (listing_special_tags && original(object, context));
  }
  return original(object, context);
}

// The special trick list offers other skaters' signature specials only while they are available.
void *special_tags(void *skater_system, void *out, TagList original) {
  listing_special_tags = true;
  auto *result = original(skater_system, out);
  listing_special_tags = false;
  return result;
}

void select(void *object, int player, const std::uint64_t *tag, Select original) {
  const auto target = tag ? unreal::read<std::uint64_t>(reinterpret_cast<Address>(tag)) : 0;
  if (active && player == 0 && reinterpret_cast<Address>(object) == system &&
      !matches_native_tag(target)) {
    console::notify(wanted == custom_tag ? "Use the first Create-A-Skater slot for this seed."
                                         : "Skater selection is locked by this seed.");
    if (diagnostic)
      diagnostic("skater_selection_denied", wanted);
    return;
  }
  original(object, player, tag);
}

void set_style(void *object, void *context, std::uint8_t style, SetStyle original) {
  if (active && wanted == custom_tag && reinterpret_cast<Address>(object) == custom_slot &&
      style != custom_style) {
    console::notify("This seed uses the Park custom skater style.");
    return;
  }
  original(object, context, style);
}

void filter_custom_slots(Address frame, void *result) {
  if (!frame || !result)
    return;
  const auto caller = unreal::read<Address>(frame + 0x10);
  if (names->path(caller) != "/Game/UI/Widgets/FrontEnd/CharacterSelect/"
                             "Widget_SkaterList.Widget_SkaterList_C."
                             "ExecuteUbergraph_Widget_SkaterList")
    return;
  const std::string_view tag = thps12_ap_ready() ? thps12_ap_skater() : wanted.c_str();
  if (tag.empty())
    return;

  struct Slots {
    Address data;
    int count, capacity;
  };

  const auto slots = unreal::read<Slots>(reinterpret_cast<Address>(result));
  const int visible = tag == custom_tag ? 1 : 0;
  // the menu gets an owned array of pointers
  // we only shorten that copy, leaving its allocation and the skater roster intact
  if (slots.data && slots.count > visible && slots.count <= slots.capacity)
    std::memcpy(static_cast<unsigned char *>(result) + offsetof(Slots, count), &visible,
                sizeof visible);
}
} // namespace thps12::skaters
