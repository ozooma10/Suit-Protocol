#pragma once

namespace SuitProtocol
{
	// The OSF UI settings schema for mod id "osf.suit-protocol", registered over
	// the bridge at runtime (src/Integration/UISettings.cpp) rather than shipped
	// as a settings/osf.suit-protocol.json drop-in. It lives in Core, with no
	// OSF UI dependency, so the offline test target can parse it and prove its
	// defaults still equal the C++ defaults in Core/LiveSettings.h.
	//
	// ASCII ONLY, deliberately: the project does not pass MSVC /utf-8, so a
	// non-ASCII byte inside this raw literal is a source-charset gamble. Every
	// float default is authored WITH a decimal point, because a schema default
	// bypasses the host's Validate and is dumped verbatim into the subscribe
	// replay.
	inline constexpr const char* kUISettingsSchemaJson = R"json({
  "id": "osf.suit-protocol",
  "title": "Suit Protocol",
  "description": "Transactional, render-only helmet sealing and the stowed-helmet visual.",
  "version": 4,
  "targetVersion": "1.5.0",
  "pages": [
    { "id": "general", "label": "General" },
    { "id": "stow", "label": "Stowed helmet" }
  ],
  "groups": [
    {
      "id": "control",
      "label": "Helmet control",
      "page": "general",
      "settings": [
        {
          "key": "mode",
          "type": "enum",
          "default": "follow_game",
          "options": ["follow_game", "manual"],
          "optionLabels": ["Smart", "Manual"],
          "widget": "segmented",
          "label": "Control mode",
          "hint": "Smart follows environmental safety and game policy, anticipates ship egress, and can seal tactically for combat. Manual limits changes to the toggle hotkey and script API."
        },
        {
          "key": "hotkeys.toggle",
          "type": "key",
          "default": "",
          "allowUnbound": true,
          "label": "Toggle helmet",
          "hint": "Seals or unseals the helmet. Unbound by default."
        },
        {
          "key": "animation.manualStyle",
          "type": "enum",
          "default": "adaptive",
          "options": ["adaptive", "full", "quick", "instant"],
          "optionLabels": ["Adaptive", "Full", "Quick", "Instant"],
          "label": "Manual transition style",
          "hint": "Adaptive uses the full animation while idle and the quick animation while moving. Instant skips animation entirely."
        }
      ]
    },
    {
      "id": "automatic",
      "label": "Automatic sealing",
      "page": "general",
      "settings": [
        {
          "key": "behavior.rampDownAnticipation",
          "type": "bool",
          "default": true,
          "label": "Seal when the landing ramp lowers",
          "hint": "In Follow game mode, starts a quick seal while you are still aboard after the current player ship lands. The actual unsafe-environment signal remains the instant safety fallback."
        },
        {
          "key": "behavior.tacticalSealInCombat",
          "type": "bool",
          "default": true,
          "label": "Seal for combat",
          "hint": "In Smart mode, entering actual combat seals the helmet in breathable areas. A manual unsealed choice still wins."
        },
        {
          "key": "behavior.combatUnsealHoldSeconds",
          "type": "float",
          "default": 4.0,
          "min": 0.0,
          "max": 15.0,
          "step": 0.25,
          "widget": "slider",
          "format": { "suffix": " s", "decimals": 2 },
          "enabledWhen": { "key": "behavior.tacticalSealInCombat", "truthy": true },
          "label": "Post-combat seal hold",
          "hint": "How long a tactical seal remains after combat ends before automatic safe unsealing may begin."
        },
        {
          "key": "behavior.rejectUnsafeUnseal",
          "type": "bool",
          "default": true,
          "label": "Refuse to unseal while unsafe",
          "hint": "Blocks every unseal request while the environment is reported as unsafe. An unknown, unreported environment never blocks the manual toggle. Turning this off lets you unseal even while exposed."
        },
        {
          "key": "behavior.autoUnsealWhenSafe",
          "type": "bool",
          "default": true,
          "label": "Unseal automatically when safe",
          "hint": "In Smart mode, unseals once a confirmed breathable environment remains stable for the dwell below. Manual choices remain sticky."
        },
        {
          "key": "behavior.safeDwellSeconds",
          "type": "float",
          "default": 0.6,
          "min": 0.0,
          "max": 15.0,
          "step": 0.1,
          "widget": "slider",
          "format": { "suffix": " s", "decimals": 1 },
          "enabledWhen": { "key": "behavior.autoUnsealWhenSafe", "truthy": true },
          "label": "Safe dwell before unsealing",
          "hint": "How long the environment must stay safe and the player steady before an automatic unseal is allowed to start."
        },
        {
          "key": "animation.automaticStyle",
          "type": "enum",
          "default": "adaptive",
          "options": ["adaptive", "full", "quick", "instant"],
          "optionLabels": ["Adaptive", "Full", "Quick", "Instant"],
          "label": "Automatic transition style",
          "hint": "Adaptive uses quick playback for automatic, predictive, and tactical changes."
        }
      ]
    },
    {
      "id": "playback",
      "label": "Playback",
      "page": "general",
      "settings": [
        {
          "key": "animation.fullSpeed",
          "type": "float",
          "default": 1.0,
          "min": 0.25,
          "max": 3.0,
          "step": 0.05,
          "widget": "slider",
          "format": { "suffix": "x", "decimals": 2 },
          "label": "Full animation speed",
          "hint": "Playback rate of the full seal and unseal scenes."
        },
        {
          "key": "animation.quickSpeed",
          "type": "float",
          "default": 5.5,
          "min": 0.5,
          "max": 8.0,
          "step": 0.1,
          "widget": "slider",
          "format": { "suffix": "x", "decimals": 2 },
          "label": "Quick animation speed",
          "hint": "Playback rate of predictive and moving transitions. Confirmed exposure and activity-blocked tactical seals remain instant."
        },
        {
          "key": "behavior.transitionCooldownSeconds",
          "type": "float",
          "default": 0.25,
          "min": 0.0,
          "max": 5.0,
          "step": 0.05,
          "widget": "slider",
          "format": { "suffix": " s", "decimals": 2 },
          "label": "Cooldown between transitions",
          "hint": "Minimum gap after a finished transition before ambient policy may start another. Manual, predictive, tactical, and critical seals bypass it."
        }
      ]
    },
    {
      "id": "stow",
      "label": "Stowed helmet",
      "page": "stow",
      "settings": [
        {
          "key": "proxy.enabled",
          "type": "bool",
          "default": true,
          "label": "Show the stowed helmet",
          "hint": "Attaches a copy of the equipped helmet to the hip while the helmet is unsealed. Turning this off removes it immediately."
        }
      ]
    }
  ]
})json";
}
