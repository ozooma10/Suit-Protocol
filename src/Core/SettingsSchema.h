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
  "version": 2,
  "targetVersion": "1.5.0",
  "presets": [
    {
      "id": "stow-subdued",
      "label": "Subdued stow",
      "description": "Tight, quickly settling helmet motion.",
      "values": {
        "proxy.spring.stiffness": 34.0,
        "proxy.spring.damping": 9.0,
        "proxy.spring.movementResponse": 0.3,
        "proxy.spring.accelerationSmoothing": 16.0,
        "proxy.spring.maxAngleDegrees": 12.0
      }
    },
    {
      "id": "stow-lively",
      "label": "Lively stow",
      "description": "Loose, wide helmet swing.",
      "values": {
        "proxy.spring.stiffness": 16.0,
        "proxy.spring.damping": 4.5,
        "proxy.spring.movementResponse": 0.85,
        "proxy.spring.accelerationSmoothing": 9.0,
        "proxy.spring.maxAngleDegrees": 30.0
      }
    }
  ],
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
          "optionLabels": ["Follow game", "Manual"],
          "widget": "segmented",
          "label": "Control mode",
          "hint": "Follow game: the game decides when the helmet is sealed and Suit Protocol animates the change it observes. Manual: only the toggle hotkey and the script API change it."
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
          "default": "full",
          "options": ["full", "quick", "instant"],
          "optionLabels": ["Full", "Quick", "Instant"],
          "label": "Manual transition style",
          "hint": "Playback used by the toggle hotkey and by manual script requests. Instant skips the animation entirely."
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
          "key": "behavior.rejectUnsafeUnseal",
          "type": "bool",
          "default": true,
          "label": "Refuse to unseal while unsafe",
          "hint": "Blocks every unseal request while an external mod reports the environment as unsafe. Turning this off lets you unseal anywhere."
        },
        {
          "key": "behavior.autoUnsealWhenSafe",
          "type": "bool",
          "default": false,
          "label": "Unseal automatically when safe",
          "hint": "Unseals on its own once the environment has been safe for the dwell below. Off by default: becoming safe leaves the helmet as it is."
        },
        {
          "key": "behavior.safeDwellSeconds",
          "type": "float",
          "default": 1.5,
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
          "default": "full",
          "options": ["full", "quick", "instant"],
          "optionLabels": ["Full", "Quick", "Instant"],
          "label": "Automatic transition style",
          "hint": "Playback used for automatic unsealing and for helmet changes the game itself makes in Follow game mode."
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
          "default": 3.5,
          "min": 0.5,
          "max": 8.0,
          "step": 0.1,
          "widget": "slider",
          "format": { "suffix": "x", "decimals": 2 },
          "label": "Quick animation speed",
          "hint": "Playback rate of quick transitions, including the critical seal fired when the environment turns unsafe."
        },
        {
          "key": "behavior.transitionCooldownSeconds",
          "type": "float",
          "default": 0.4,
          "min": 0.0,
          "max": 5.0,
          "step": 0.05,
          "widget": "slider",
          "format": { "suffix": " s", "decimals": 2 },
          "label": "Cooldown between transitions",
          "hint": "Minimum gap after a finished transition before the next one may start. Critical seals ignore it."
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
        },
        {
          "key": "proxy.spring.enabled",
          "type": "bool",
          "default": true,
          "enabledWhen": { "key": "proxy.enabled", "truthy": true },
          "label": "Procedural motion",
          "hint": "Lets the stowed helmet lag behind pelvis movement instead of sitting rigid. Turning this off restores the authored rest pose."
        }
      ]
    },
    {
      "id": "spring",
      "label": "Motion tuning",
      "page": "stow",
      "collapsed": true,
      "visibleWhen": { "key": "proxy.enabled", "truthy": true },
      "settings": [
        {
          "type": "note",
          "id": "spring.note",
          "style": "info",
          "text": "Advanced tuning for the stowed helmet's procedural swing. The **Subdued** and **Lively** presets are good starting points."
        },
        {
          "key": "proxy.spring.stiffness",
          "type": "float",
          "default": 24.0,
          "min": 1.0,
          "max": 80.0,
          "step": 0.5,
          "widget": "slider",
          "format": { "decimals": 1 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Stiffness",
          "hint": "How strongly the helmet is pulled back to its rest pose. Higher settles faster."
        },
        {
          "key": "proxy.spring.damping",
          "type": "float",
          "default": 6.5,
          "min": 0.5,
          "max": 30.0,
          "step": 0.1,
          "widget": "slider",
          "format": { "decimals": 1 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Damping",
          "hint": "How much bounce is removed. Higher stops the swing sooner."
        },
        {
          "key": "proxy.spring.movementResponse",
          "type": "float",
          "default": 0.55,
          "min": 0.0,
          "max": 2.0,
          "step": 0.01,
          "widget": "slider",
          "format": { "decimals": 2 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Movement response",
          "hint": "How hard a change in pelvis velocity kicks the helmet. 0 leaves it still."
        },
        {
          "key": "proxy.spring.accelerationSmoothing",
          "type": "float",
          "default": 12.0,
          "min": 1.0,
          "max": 60.0,
          "step": 0.5,
          "widget": "slider",
          "format": { "decimals": 1 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Acceleration smoothing",
          "hint": "How quickly movement impulses are accepted. Higher reacts sooner but is jumpier."
        },
        {
          "key": "proxy.spring.maxAngleDegrees",
          "type": "float",
          "default": 22.0,
          "min": 0.0,
          "max": 60.0,
          "step": 1.0,
          "widget": "slider",
          "format": { "suffix": " deg", "decimals": 0 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Maximum swing",
          "hint": "Hard cone the swing is clamped to. 0 pins the helmet to its rest pose."
        },
        {
          "key": "proxy.spring.teleportDistance",
          "type": "float",
          "default": 2.0,
          "min": 0.1,
          "max": 50.0,
          "step": 0.1,
          "widget": "slider",
          "format": { "decimals": 2 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Teleport threshold",
          "hint": "Anchor jump per frame, in game units, treated as a teleport. The spring resets instead of swinging wildly."
        },
        {
          "key": "proxy.spring.resetDeltaSeconds",
          "type": "float",
          "default": 0.25,
          "min": 0.05,
          "max": 1.0,
          "step": 0.01,
          "widget": "slider",
          "format": { "suffix": " s", "decimals": 2 },
          "enabledWhen": { "key": "proxy.spring.enabled", "truthy": true },
          "label": "Frame-gap reset",
          "hint": "Frame gap longer than this is treated as a hitch or a load, and the spring resets."
        }
      ]
    }
  ]
})json";
}
