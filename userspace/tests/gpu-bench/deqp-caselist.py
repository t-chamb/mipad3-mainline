#!/usr/bin/env python3
"""deqp-caselist.py MUSTPASS_DIR > cases.txt

Picks, from the Vulkan conformance must-pass list, the tests that exercise what the pass-type
change in the PowerVR driver touches: whole groups where they are small, every Nth test (a
fixed, repeatable choice) where they are huge.
"""
import os
import sys

d = sys.argv[1]
names = []
for f in open(os.path.join(d, "vk-default.txt")):
    f = f.strip()
    if f:
        names += [l.strip() for l in open(os.path.join(d, f)) if l.strip()]

# (prefix, take every Nth)
GROUPS = [
    ("dEQP-VK.api.smoke.", 1),
    ("dEQP-VK.pipeline.monolithic.color_write_enable", 1),
    ("dEQP-VK.pipeline.monolithic.multisample.", 4),
    ("dEQP-VK.pipeline.monolithic.multisample_shader_builtin.", 1),
    ("dEQP-VK.pipeline.monolithic.multisample_interpolation.", 1),
    ("dEQP-VK.pipeline.monolithic.extended_dynamic_state.", 3),
    ("dEQP-VK.pipeline.monolithic.blend.", 20),
    ("dEQP-VK.pipeline.monolithic.depth.", 20),
    ("dEQP-VK.pipeline.monolithic.stencil.", 100),
    ("dEQP-VK.pipeline.monolithic.logic_op.", 4),
    ("dEQP-VK.pipeline.monolithic.framebuffer_attachment.", 1),
    ("dEQP-VK.pipeline.monolithic.render_to_image.", 5),
    ("dEQP-VK.pipeline.monolithic.misc.", 1),
    ("dEQP-VK.fragment_operations.", 1),
    ("dEQP-VK.glsl.discard.", 1),
    ("dEQP-VK.glsl.derivate.", 4),
    ("dEQP-VK.glsl.builtin_var.", 1),
    ("dEQP-VK.draw.", 40),
    ("dEQP-VK.rasterization.", 30),
    ("dEQP-VK.dynamic_state.", 1),
    ("dEQP-VK.query_pool.occlusion_query.", 1),
    ("dEQP-VK.renderpasses.renderpass1.", 40),
    ("dEQP-VK.renderpasses.renderpass2.", 160),
    ("dEQP-VK.renderpasses.dynamic_rendering.", 160),
]
# In the sampled dynamic-state group, the tests about exactly this state are all taken.
ALWAYS = ("sample_mask", "alpha_to_coverage", "alpha_to_one", "rasterization_samples", "color_write")

picked = []
for prefix, step in GROUPS:
    group = [n for n in names if n.startswith(prefix)]
    take = [n for i, n in enumerate(group) if i % step == 0 or (step > 1 and "extended_dynamic_state" in prefix and any(a in n for a in ALWAYS))]
    print(f"{len(take):6d} of {len(group):6d}  {prefix}", file=sys.stderr)
    picked += take
seen = set()
for n in picked:
    if n not in seen:
        seen.add(n)
        print(n)
print(f"{len(seen):6d} tests", file=sys.stderr)
