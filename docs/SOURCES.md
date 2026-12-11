# Reference revisions

| Reference | Revision | Used for |
| --- | --- | --- |
| [APCpp](https://github.com/randomcodegen/APCpp) | `669e1a090b75f7a735e3b6c52cc33e3fab23f3bb` with the Wine root-store patch | Networking dependency and AP API |
| [MinHook](https://github.com/TsudaKageyu/minhook/tree/v1.3.4) | `c3fcafdc10146beb5919319d0683e44e3c30d537` | x64 detours |
| [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS/tree/8333063595fa3c49ad307f3b0f732accbb760d25) | `8333063595fa3c49ad307f3b0f732accbb760d25` / `3.0.1-1181-g83330635` | C++ mod lifecycle and Unreal reflection |

The THPS1+2 console draws through Unreal Canvas.

The release includes APCpp under LGPL-2.1.

UE4SS runtime/proxy/archive hashes and all additional header revisions are in `client/ue4ss/dependency.json`.  
Configure checks source/header revisions and runtime identity.
