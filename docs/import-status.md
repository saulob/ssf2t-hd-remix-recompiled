# Import status

194 imports from `xboxkrnl.exe` and `xam.xex`, checked against the ReXGlue 0.16.1 SDK (`REX_EXPORT`, `REX_HOOK_RAW`, `REX_XAM_BODY`, `REX_EXPORT_STUB`).

| Category | Count | Meaning |
|---|---:|---|
| SDK | 184 | Has a function in ReXGlue; some, such as the `VdInitializeEngines` group below, only return a fixed value |
| SDK-STUB | 10 | Registered by ReXGlue as a stub (`REX_EXPORT_STUB`) |
| Unresolved | 0 | Every import was found in the SDK |

## Imports needing project attention

- `XGetVideoMode`: Geometry Wars forces the non-HD video mode in `aspect_render.cpp`. Not yet ported; decide after the first log.
- `XamShowAchievementsUI`: SDK stub, replaced by a hook on the game's wrapper `sub_839C4480` that opens the Achievements overlay (see [save-and-achievements.md](save-and-achievements.md)). `XamShowMarketplaceUI` stays an SDK stub: the generated code links to it, but the port removes the menu states that led to it (see [online.md](online.md#purchase-screens)).
- `XamContentInstall`, `XamShowGameInviteUI`, `XamShowGamerCardUIForXUID`, `XamShowPlayerReviewUI`, `XamShowPlayersUI`, `XamVoiceSubmitPacket`, `NetDll_XNetGetConnectStatus`, `NetDll_XNetQosLookup`: SDK stubs; these are online or UI calls and are not needed for offline startup.
- `VdInitializeEngines`, `VdSetSystemCommandBufferGpuIdentifierAddress`, `VdShutdownEngines`: no-ops of the SDK in the graphics path. Watch the first log for their effect on Xenos init; the Geometry Wars and Hard Corps Xenos patches do not change them.
- `XAudioGetVoiceCategoryVolume`: returns a fixed 1.0.

Online and voice imports (`NetDll_*`, `XamVoice*`, `XamShow*UI`) are not required for offline boot.
