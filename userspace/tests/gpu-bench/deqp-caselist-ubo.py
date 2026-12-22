#!/usr/bin/env python3
"""deqp-caselist-ubo.py MUSTPASS_DIR > cases.txt

Picks, from the Vulkan conformance must-pass list, the tests that exercise uniform buffer
loads in the PowerVR driver: buffer layouts, loads outside of the descriptor's range (robust
buffer access), null descriptors, and the ways a descriptor reaches a draw (sets, push
descriptors, templates, secondary command buffers). Whole groups where they are small,
every Nth test (a fixed, repeatable choice) where they are huge.
"""
import os
import re
import sys

d = sys.argv[1]
names = []
for f in open(os.path.join(d, "vk-default.txt")):
    f = f.strip()
    if f:
        names += [l.strip() for l in open(os.path.join(d, f)) if l.strip()]

# (prefix, the name also has to match this, take every Nth)
GROUPS = [
    ("dEQP-VK.api.smoke.", None, 1),
    ("dEQP-VK.ubo.", None, 1),
    ("dEQP-VK.robustness.buffer_access.", None, 1),
    ("dEQP-VK.robustness.robustness2.", r"\.uniform_buffer\.", 3),
    ("dEQP-VK.binding_model.shader_access.", r"\.uniform_buffer\.", 2),
    ("dEQP-VK.binding_model.descriptorset_random.", None, 40),
    ("dEQP-VK.binding_model.descriptor_copy.", None, 1),
    ("dEQP-VK.binding_model.descriptor_update.", None, 1),
    ("dEQP-VK.pipeline.monolithic.push_descriptor.", None, 1),
    ("dEQP-VK.glsl.matrix.", None, 1),
    ("dEQP-VK.glsl.swizzles.", None, 1),
    ("dEQP-VK.glsl.struct.", None, 1),
    ("dEQP-VK.glsl.indexing.", None, 1),
    ("dEQP-VK.glsl.loops.", None, 1),
    ("dEQP-VK.glsl.arrays.", None, 1),
    ("dEQP-VK.glsl.functions.", None, 1),
    ("dEQP-VK.glsl.operator.", None, 2),
    ("dEQP-VK.glsl.builtin.", None, 2),
    ("dEQP-VK.glsl.conversions.", None, 2),
    ("dEQP-VK.glsl.texture_functions.", None, 8),
    ("dEQP-VK.compute.", None, 40),
    ("dEQP-VK.draw.", None, 40),
]

for prefix, pattern, nth in GROUPS:
    group = [n for n in names
             if n.startswith(prefix) and (pattern is None or re.search(pattern, n))]
    picked = group[::nth]
    sys.stderr.write(f"{prefix:50s} {len(picked):6d} of {len(group)}\n")
    for n in picked:
        print(n)
