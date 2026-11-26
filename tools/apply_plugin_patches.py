#!/usr/bin/env python3
"""Prepare the repository for the new plugin: a few small, exact edits in three files.

1. CMakeLists.txt: embed plugin/assets/*.png (the panel artwork) into the plugin, and
   leave out JUCE's hidden MIDI-CC parameters (the plugin ignores host controllers).
2. src/core/board.h: add Board::set_diagnostics(bool). Its default keeps everything as
   before, so the standalone engine and the tests are unchanged. The plugin switches the
   per-step diagnostic counters off with it. Plus two speed-ups with the same behaviour:
   a counter instead of a 64-bit division per step, a cached DSP memory pointer, and
   bdma() called only when a transfer is pending.
3. vendor/adsp2181/adsp2181_core.c and .h: leave the interrupt check early when no
   interrupt line is asserted or latched (the result is the same), and an optional check
   before every instruction (adsp2181_set_check_each).
4. Board::enable_batching() in board.h: the DSP runs up to eight instructions per call
   with the per-step board work replayed afterwards, same results as single steps. The
   plugin switches it on; everything else keeps single steps.
5. In batched mode the firmware's idle loop (PM 0x69..0x6b, waiting for the timer
   handler's flag) is skipped forward when the core shows that running it would change
   nothing but the program counter and the cycle count. Same results, verified frame by
   frame against single steps including all DSP registers.
6. Board::live_outs: the six individual outputs (pan OUT1..OUT6), captured from the
   converter words the firmware already sends, next to the stereo pair.

Each edit replaces exact text and is skipped if it is already there; if any piece is
missing the script writes nothing to that file. Running it twice is harmless.
Run it from the repository root:
    python3 tools/apply_plugin_patches.py
"""
import sys
from pathlib import Path

PATCHES = {
    "CMakeLists.txt": ("juce_add_binary_data", [
        ("    target_sources(DrumStationPlugin PRIVATE plugin/PluginProcessor.cpp)\n",
         "    target_sources(DrumStationPlugin PRIVATE plugin/PluginProcessor.cpp)\n"
         "    # Panel artwork for the plugin editor (made by tools/slice_assets.py from tools/assets).\n"
         "    file(GLOB DRUMSTATION_PLUGIN_ASSETS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/plugin/assets/*.png)\n"
         "    juce_add_binary_data(DrumStationAssets SOURCES ${DRUMSTATION_PLUGIN_ASSETS})\n"
         "    target_link_libraries(DrumStationPlugin PRIVATE DrumStationAssets)\n"
         "    # The plugin ignores host controllers, so skip JUCE's 2048 hidden MIDI-CC parameters.\n"
         "    target_compile_definitions(DrumStationPlugin PRIVATE JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0)\n"),
    ]),
    "src/core/board.h": ("set_diagnostics", [
        ("    bool record=false;\n",
         "    bool record=false;\n"
         "    // Per-step counters (reads, writes, coverage). Off saves work in a plugin.\n"
         "    bool diagnostics=true;\n"),
        ("            ++reads[a];\n",
         "            if (diagnostics) ++reads[a];\n"),
        ("            ++writes[a];\n",
         "            if (diagnostics) ++writes[a];\n"),
        ("    void attach_traces(",
         "    void set_diagnostics(bool on) {\n"
         "        diagnostics=on;\n"
         "        if (on) mcu.trace=[this](uint16_t pc) { ++coverage[pc]; };\n"
         "        else mcu.trace=nullptr;  // the controller core skips a null hook\n"
         "    }\n"
         "    void attach_traces("),
        # Speed, same behaviour: the step loop runs 33 million times a second.
        ("    uint64_t transfers=0, idma_writes=0, dsp_steps=0;\n",
         "    uint64_t transfers=0, idma_writes=0, dsp_steps=0;\n"
         "    // dsp_steps % 16000 kept as a counter, so the step loop needs no 64-bit division.\n"
         "    uint32_t irq6_phase=0;\n"
         "    // The DSP's data memory. adsp2181_dm() is a call into another file; the pointer never changes.\n"
         "    uint16_t *dm_cache=nullptr;\n"),
        ("        adsp2181_set_user(dsp.get(),this);\n",
         "        adsp2181_set_user(dsp.get(),this);\n"
         "        dm_cache=adsp2181_dm(dsp.get());\n"),
        ("        auto dm=adsp2181_dm(dsp.get());\n        unsigned count=dm[0x3fe4]&0x3fff;\n",
         "        auto dm=dm_cache;\n        unsigned count=dm[0x3fe4]&0x3fff;\n"),
        ("            auto dm=adsp2181_dm(dsp.get());\n            if(++timer_phase",
         "            auto dm=dm_cache;\n            if(++timer_phase"),
        ("        if(experimental && dsp_steps%16000==0) mcu.m_if |= 1<<6;\n",
         "        if(++irq6_phase==16000) { irq6_phase=0; if(experimental) mcu.m_if |= 1<<6; }\n"),
        ("        if (control&8) { adsp2181_reset(dsp.get()); }\n",
         "        if (control&8) { adsp2181_reset(dsp.get()); if(batched) arm_batching(); }\n"),
        ("        bdma();\n",
         "        // Calling bdma() costs more than its own early return; only call it when a word count is\n"
         "        // pending. In a batch only the last instruction can have started one (see after_step).\n"
         "        if(last && (dm_cache[0x3fe4]&0x3fff)) bdma();\n"),
        # Batched mode (off by default): the DSP runs up to eight instructions per call instead of
        # one, and the per-step board work is replayed afterwards. See enable_batching().
        ("    uint16_t *dm_cache=nullptr;\n",
         "    uint16_t *dm_cache=nullptr;\n"
         "    // Batched mode (enable_batching): same results as step() by step(), fewer calls.\n"
         "    bool batched=false, in_batch=false, old_timer_enabled=false;\n"
         "    unsigned timer_toggles=0;\n"
         "    uint64_t toggle_cycle=0, old_timer_phase=0;\n"
         "    // Batches where the replay could not match single steps exactly; 0 on the tested firmware.\n"
         "    uint64_t batch_anomalies=0;\n"),
        ("                Board *active=static_cast<Board*>(adsp2181_user(cpu));\n"
         "                active->timer_enabled=enabled; active->timer_phase=0;\n",
         "                Board *active=static_cast<Board*>(adsp2181_user(cpu));\n"
         "                // In a batch the replay needs the state from before this instruction.\n"
         "                if(active->in_batch && active->timer_toggles++==0) {\n"
         "                    active->old_timer_enabled=active->timer_enabled;\n"
         "                    active->old_timer_phase=active->timer_phase;\n"
         "                    active->toggle_cycle=adsp2181_cycles(cpu);\n"
         "                }\n"
         "                active->timer_enabled=enabled; active->timer_phase=0;\n"),
        ("    void step() {\n        adsp2181_run(dsp.get(),1);\n        ++dsp_steps;\n",
         "    void step() {\n        adsp2181_run(dsp.get(),1);\n        ++dsp_steps;\n        after_step(true);\n    }\n"
         "    // Everything a step does after its DSP instruction. A batch replays it once per\n"
         "    // instruction; only its last one can have started a BDMA (the batch stops there).\n"
         "    void after_step(bool last) {\n"),
        ("    std::array<int16_t,2> firmware_frame() {\n        for(unsigned i=0; i<756; ++i) {\n",
         "    // Batched mode: up to eight DSP instructions per call, as many as fit before the\n"
         "    // controller's next turn, the next timer interrupt, or a BDMA start (the core stops\n"
         "    // right after a write to the BDMA word count). The interrupt check runs before every\n"
         "    // instruction (adsp2181_set_check_each), so a batch of n behaves as n single steps.\n"
         "    // The firmware never reads the timer count, so its decrements can follow the batch.\n"
         "    void enable_batching() { batched=true; adsp2181_set_check_each(dsp.get(),1); arm_batching(); }\n"
         "    // The core stops right after a write to the BDMA word count, and counts writes to the\n"
         "    // timer count (only to detect a replay that could differ). A DSP reset disarms both.\n"
         "    void arm_batching() {\n"
         "        adsp2181_stop_on_dm_write(dsp.get(),0x3fe4,1);\n"
         "        adsp2181_latch_dm_write(dsp.get(),0x3ffc,1);\n"
         "        tcount_writes=0;\n"
         "        // A reset turns the core's per-instruction coverage count back on; batched mode never reads it.\n"
         "        adsp2181_coverage_gate(dsp.get(),0);\n"
         "    }\n"
         "    uint32_t tcount_writes=0;\n"
         "    bool skip_wait_loop=true;\n"
         "    uint64_t skipped_steps=0;\n"
         "    unsigned run_batch(unsigned limit) {\n"
         "        unsigned n=limit;\n"
         "        if(dm_cache[0x3fe4]&0x3fff) n=1;  // a pending BDMA follows the next instruction\n"
         "        if(timer_enabled) {\n"
         "            const uint64_t scale=(dm_cache[0x3ffb]&255)+1;\n"
         "            const uint64_t first=timer_phase+1>=scale ? 1 : scale-timer_phase;\n"
         "            n=unsigned(std::min<uint64_t>(n, first+uint64_t(dm_cache[0x3ffc])*scale));\n"
         "        }\n"
         "        const uint64_t c0=adsp2181_cycles(dsp.get());\n"
         "        in_batch=true; timer_toggles=0;\n"
         "        // The firmware's idle loop (PM 0x69..0x6b polls DM 0x3df1, which the timer handler\n"
         "        // sets) is fast-forwarded when the core can show it would change nothing else.\n"
         "        if(skip_wait_loop && adsp2181_skip_wait_loop(dsp.get(),0x69,0x3df1,int(n))) skipped_steps+=n;\n"
         "        else adsp2181_run(dsp.get(),int(n));\n"
         "        in_batch=false;\n"
         "        unsigned k=unsigned(adsp2181_cycles(dsp.get())-c0);\n"
         "        if(k==0) k=n;  // IDMA boot hold: the steps pass with the core held\n"
         "        const uint32_t writes=adsp2181_latched_dm_writes(dsp.get());\n"
         "        if(writes!=tcount_writes) { if(timer_enabled) ++batch_anomalies; tcount_writes=writes; }\n"
         "        if(!timer_toggles && sequencer_ram_writes.empty() && event_pos>=midi_events.size() &&\n"
         "           midi_pos>=midi.size() && !record) {\n"
         "            replay_quickly(k-1);\n"
         "            ++dsp_steps;\n"
         "            after_step(true);\n"
         "            return k;\n"
         "        }\n"
         "        const bool new_enabled=timer_enabled;\n"
         "        unsigned toggle_at=k;\n"
         "        if(timer_toggles) {\n"
         "            if(timer_toggles>1) ++batch_anomalies;\n"
         "            toggle_at=unsigned(toggle_cycle-c0);\n"
         "            timer_enabled=old_timer_enabled; timer_phase=old_timer_phase;\n"
         "        }\n"
         "        const uint64_t irqs=timer_irqs;\n"
         "        for(unsigned j=0; j<k; ++j) {\n"
         "            if(j==toggle_at) { timer_enabled=new_enabled; timer_phase=0; }\n"
         "            ++dsp_steps;\n"
         "            after_step(j+1==k);\n"
         "            if(timer_irqs!=irqs && j+1<k) ++batch_anomalies;  // the DSP ran past an interrupt\n"
         "        }\n"
         "        return k;\n"
         "    }\n"
         "    // after_step() for m steps at once, when only the timer, IRQ6 and live MIDI are in play.\n"
         "    // The batch length guarantees no timer interrupt among them, and the controller does\n"
         "    // not run, so at most one MIDI byte arrives (it sets the flag that holds the next).\n"
         "    void replay_quickly(unsigned m) {\n"
         "        if(!m) return;\n"
         "        if(timer_enabled) {\n"
         "            const uint64_t scale=(dm_cache[0x3ffb]&255)+1;\n"
         "            const uint64_t first=timer_phase+1>=scale ? 1 : scale-timer_phase;\n"
         "            uint64_t ticks=0;\n"
         "            if(m>=first) { ticks=1+(m-first)/scale; timer_phase=(m-first)%scale; }\n"
         "            else timer_phase+=m;\n"
         "            dm_cache[0x3ffc]=uint16_t(dm_cache[0x3ffc]-ticks);\n"
         "        }\n"
         "        irq6_phase+=m;\n"
         "        if(irq6_phase>=16000) { irq6_phase-=16000; if(experimental) mcu.m_if |= 1<<6; }\n"
         "        if(!live_midi.empty() && !(mcu.m_if&(1<<9)) && (mcu.m_cpu[0].ie&(1<<9))) {\n"
         "            const uint64_t at=std::max(dsp_steps+1,next_live_midi);\n"
         "            if(at<=dsp_steps+m) {\n"
         "                ram[0x1b]=live_midi.front();\n"
         "                live_midi.pop_front();\n"
         "                next_live_midi=at+live_midi_byte_steps;\n"
         "                mcu.m_if |= 1<<9;\n"
         "                ++live_midi_delivered;\n"
         "            }\n"
         "        }\n"
         "        dsp_steps+=m;\n"
         "    }\n"
         "    std::array<int16_t,2> firmware_frame() {\n"
         "        if(batched) {\n"
         "            for(unsigned i=0; i<756; i+=8) {\n"
         "                mcu.run(1);\n"
         "                for(unsigned left=std::min(8u,756u-i); left;) left-=run_batch(left);\n"
         "            }\n"
         "            return {live_left, live_right};\n"
         "        }\n"
         "        for(unsigned i=0; i<756; ++i) {\n"),
        # The six individual outputs, captured from the timer handler's converter words.
        ('    int16_t live_left=0, live_right=0;\n',
         '    int16_t live_left=0, live_right=0;\n    // The six individual outputs (pan settings OUT1..OUT6), published with the stereo pair.\n    std::array<int16_t,6> live_outs{}, pending_outs{};\n'),
        ('                if(port==1 && phase==2) { active->left_sample=int16_t(value); active->have_left=true; }\n',
         '                // The other six words are the individual outputs, from the slots the\n                // timer handler (PM 09A5) sends: OUT1 3FC1 and OUT2 3FC3 on TX1, OUT3..OUT6\n                // 3FC5, 3FC7, 3FC9, 3FCB on TX0.\n                if(port==1 && phase==1) active->pending_outs[0]=int16_t(value);\n                else if(port==1 && phase==3) active->pending_outs[1]=int16_t(value);\n                else if(port==0) {\n                    static constexpr int slot[5]={-1,4,3,5,2};  // phase -> output index\n                    if(phase>=1 && phase<=4) active->pending_outs[size_t(slot[phase])]=int16_t(value);\n                }\n                if(port==1 && phase==2) { active->left_sample=int16_t(value); active->have_left=true; }\n'),
        ('                    active->live_right=int16_t(value);\n',
         '                    active->live_right=int16_t(value);\n                    active->live_outs=active->pending_outs;\n'),
    ]),
    "vendor/adsp2181/adsp2181_core.c": ("Fast path, same result", [
        # Optional interrupt check before every instruction, so one run of n instructions
        # behaves exactly as n runs of one (used by the board's batched mode).
        ("    UINT8 coverage_on;\n",
         "    UINT8 coverage_on;\n"
         "    /* Check interrupts before every instruction instead of once per run: a run of n\n"
         "     * then behaves exactly as n runs of one. Off by default. */\n"
         "    UINT8 check_each;\n"),
        ("\n\tcheck_irqs(adsp);\n\n\tdo\n\t{\n",
         "\n\tif (!adsp->check_each)\n\t\tcheck_irqs(adsp);\n\n\tdo\n\t{\n\t\tif (adsp->check_each)\n\t\t\tcheck_irqs(adsp);\n"),
        ("void adsp2181_coverage_gate(adsp2181_t *a, int on)\n{\n",
         "void adsp2181_set_check_each(adsp2181_t *a, int on)\n{\n    if (a) a->check_each = on != 0;\n}\n"
         "void adsp2181_coverage_gate(adsp2181_t *a, int on)\n{\n"),
        ("    UINT8 check;\n    if (!adsp->interrupts_enabled)\n        return;\n",
         "    UINT8 check;\n    if (!adsp->interrupts_enabled)\n        return;\n"
         "    /* Fast path, same result: every TRY_IRQ below tests a state or a latch byte, so with\n"
         "     * all eighteen clear none can fire. Runs once per instruction, so it is worth it. */\n"
         "    {\n"
         "        UINT64 state, latch;\n"
         "        memcpy(&state, adsp->irq_state, 8);\n"
         "        memcpy(&latch, adsp->irq_latch, 8);\n"
         "        if (!(state | latch | adsp->irq_state[8] | adsp->irq_latch[8]))\n"
         "            return;\n"
         "    }\n"),
        # Fast-forward of the firmware's idle wait loop, only when provably without effect.
        ('void adsp2181_set_check_each(adsp2181_t *a, int on)\n{\n',
         '/* Fast-forward a firmware wait loop of the form\n *     start:   AX0 = DM(flag)\n *     start+1: AR = AX0          (ALU pass: AZ set, AN/AV/AC clear for zero)\n *     start+2: IF EQ JUMP start\n * by n instructions without decoding them, when n single steps provably change nothing\n * but PC, PPC and the cycle count: the flag word, AX0 and AR are zero, ASTAT already holds\n * what the pass leaves, no interrupt can be taken (check_each mode, nothing latched or\n * asserted), and no hook (coverage, watches, traces, DO-loop end) looks at these addresses.\n * Returns n when it advanced, 0 when the caller must execute normally. */\nint adsp2181_skip_wait_loop(adsp2181_t *a, uint16_t start, uint16_t flag, int n)\n{\n    UINT32 off;\n    UINT64 state, latch;\n    if (!a)\n        return 0;\n    off = (a->pc & 0x3fff) - start;\n    if (off > 2 || a->pc > 0x3fff || n <= 0)\n        return 0;\n    if (start > 0x1ffd || flag < 0x2000 || flag > 0x3fff)\n        return 0;\n    if (a->data[flag] | (a->core.ax0.u & 0xffff) | (a->core.ar.u & 0xffff))\n        return 0;\n    if (a->astat != ((a->astat & a->astat_clear) | ZFLAG))\n        return 0;\n    memcpy(&state, a->irq_state, 8);\n    memcpy(&latch, a->irq_latch, 8);\n    if (a->interrupts_enabled && (state | latch | a->irq_state[8] | a->irq_latch[8]))\n        return 0;\n    if (!a->check_each || a->idle || a->idma_boot_hold || a->coverage_on ||\n        a->exec_history_enabled || a->trace_budget > 0)\n        return 0;\n    if ((a->program[start] & 0xffffff) != (0x800000u | ((UINT32)flag << 4)) ||\n        (a->program[start + 1] & 0xffffff) != 0x22780fu ||\n        (a->program[start + 2] & 0xffffff) != (0x180000u | ((UINT32)start << 4)))\n        return 0;\n    if (a->force_pm_fetch[start] | a->force_pm_fetch[start + 1] | a->force_pm_fetch[start + 2])\n        return 0;\n    if (a->watch_gate && (a->watch_exec[start] | a->watch_exec[start + 1] |\n                          a->watch_exec[start + 2] | a->watch_dm[flag]))\n        return 0;\n    if (a->loop_sp && (a->loop & 0x3fff) - start <= 2)\n        return 0;\n    a->pc = start + (off + (UINT32)n) % 3;\n    a->ppc = start + (off + (UINT32)n + 2) % 3;\n    a->cycles += (UINT64)n;\n    return n;\n}\nvoid adsp2181_set_check_each(adsp2181_t *a, int on)\n{\n'),
    ]),
    "vendor/adsp2181/adsp2181_core.h": ("adsp2181_set_check_each", [
        ("void adsp2181_coverage_gate(adsp2181_t *cpu, int on);\n",
         "void adsp2181_coverage_gate(adsp2181_t *cpu, int on);\n"
         "/* Check interrupts before every instruction, so a run of n behaves as n runs of one. */\n"
         "void adsp2181_set_check_each(adsp2181_t *cpu, int on);\n"),
        # Declaration of the wait-loop fast-forward.
        ('void adsp2181_set_check_each(adsp2181_t *cpu, int on);\n',
         'void adsp2181_set_check_each(adsp2181_t *cpu, int on);\n/* Fast-forward the wait loop at start (see the .c file); n when done, 0 to run normally. */\nint adsp2181_skip_wait_loop(adsp2181_t *cpu, uint16_t start, uint16_t flag, int n);\n'),
    ]),
}


def patch(root, name):
    _marker, edits = PATCHES[name]
    path = Path(root) / name
    text = path.read_text()
    applied = 0
    for old, new in edits:
        if new in text:
            continue  # this edit is already there
        count = text.count(old)
        if count != 1:
            raise SystemExit(f"{name}: expected this text once, found it {count} times, nothing written:\n{old}")
        text = text.replace(old, new)
        applied += 1
    if applied:
        path.write_text(text)
    print(f"{name}: {applied} of {len(edits)} edits applied" + ("" if applied else " (already patched)"))


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    for name in PATCHES:
        patch(root, name)
