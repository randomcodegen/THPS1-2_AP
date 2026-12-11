#include <Mod/CppUserModBase.hpp>
#include <thread>

void start_adapter();
void bootstrap_adapter() noexcept;
void prepare_adapter() noexcept;

class ArchipelagoMod final : public RC::CppUserModBase {
  std::thread preparation;

public:
  ArchipelagoMod() {
    ModName = STR("THPS12 Archipelago");
    ModVersion = STR("1.0.1");
    ModDescription = STR("Native Archipelago client for THPS1+2 on Steam and Epic");
    ModAuthors = STR("THPS12 AP contributors");
    bootstrap_adapter();
    // let UE4SS finish loading while Steams protection stub unpacks the executable
    preparation = std::thread(prepare_adapter);
    register_on_unreal_init([](RC::CppUserModBase *mod) {
      static_cast<ArchipelagoMod *>(mod)->preparation.join();
      start_adapter();
    });
  }

  ~ArchipelagoMod() override {
    if (preparation.joinable())
      preparation.join();
  }
};

extern "C" __declspec(dllexport) RC::CppUserModBase *start_mod() {
  return new ArchipelagoMod;
}

extern "C" __declspec(dllexport) void uninstall_mod(RC::CppUserModBase *mod) {
  delete mod;
}
