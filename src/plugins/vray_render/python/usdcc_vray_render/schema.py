"""V-Ray's settings as usdcc offers them (docs/done/VRAY_RENDER.md section 5.1): the V-Ray Render
panel's (interactive) and final renders' (production), as usdcc.render.setting() dicts. A setting
both have is the same attribute with the same meaning, so a value means the same in either.

The helper applies them to V-Ray's own settings plugins: interactive_settings() and
final_settings() in helper/vray_helper.py. V-Ray's interactive mode reads SettingsRTEngine where
production reads the image sampler, so the two lists differ in sampling."""

import usdcc.render as render

from . import config

ENGINE = "vray:engine"


def engine():
    return render.setting(ENGINE, "Engine", "choice", config.get(config.ENGINE), choices=config.ENGINES,
                          help="CPU, or an NVIDIA GPU with CUDA or RTX")


def global_illumination():
    return render.setting("vray:gi", "Global illumination", "bool", True, group="Lighting",
                          help="Indirect light. Off renders direct light only, faster")


def interactive():
    """The V-Ray Render panel's settings, with V-Ray's own defaults for interactive rendering."""
    return [
        engine(),
        render.setting("vray:noiseThreshold", "Noise threshold", "float", 0.001, group="Sampling", minimum=0.0,
                       maximum=1.0, help="A pixel stops being refined once its noise is below this. 0: never",
                       role="noiseThreshold"),
        render.setting("vray:maxSamples", "Max samples", "int", 10000, group="Sampling", minimum=0, maximum=1000000,
                       help="Paths per pixel at most. 0: no limit", role="samples"),
        render.setting("vray:maxTime", "Max time (min)", "float", 0.0, group="Sampling", minimum=0.0, maximum=1440.0,
                       help="How long it refines at most, in minutes. 0: no limit", role="timeLimit", role_scale=60.0),
        global_illumination(),
        render.setting("vray:giDepth", "GI depth", "int", 3, group="Lighting", minimum=0, maximum=100,
                       help="Bounces of indirect light at most"),
    ]


def final():
    """Final renders' settings (final.py)."""
    return [
        engine(),
        render.setting("vray:noiseThreshold", "Noise threshold", "float", 0.01, group="Image sampler", minimum=0.0,
                       maximum=1.0, help="The progressive sampler stops refining a pixel below this noise",
                       role="noiseThreshold"),
        render.setting("vray:minSubdivs", "Min subdivs", "int", 1, group="Image sampler", minimum=1, maximum=1000),
        render.setting("vray:maxSubdivs", "Max subdivs", "int", 100, group="Image sampler", minimum=1, maximum=10000),
        global_illumination(),
    ]
