# The RAD digital card is revision 0xd0, and on MACE its words are the CPU's

Read out of IRIX 6.5.30's `rad_dd.o` (IP32 and IP30 builds). Not yet seen
working in a booted IRIX: update this line when it has been.

- The driver takes the board type from the high digit of the PCI revision:
  7 is the MediaIO card, 12 the Octane's onboard part, 13 the digital-only
  card. For 13 it makes no analog devices or clock generators 0 and 1.
- The free-running counter is never started by the driver for 13, as for 7, so
  it runs from reset.
- Descriptor index: ATOD 0, DTOA 1, AES in 2, AES out 3, ADAT in 4, ADAT out
  5, AES subcode 6, ADAT subcode 7. ADAT rings are 0x1000 words (512 frames of
  8), the others 0x400.
- Start waits for position word B to change, about 500 us at a time, six
  tries. An input must count even with no signal.
- Status slot: word 0x78 bit 6 set = ADAT receiver not locked. Word 0x7c bit
  19 set = no AES input; bits 26:24 its rate (1 or 4: 48 kHz, 2 or 5: 44.1,
  3 or 7: 32). The driver wants either to hold for 500 looks.
- **Word order.** The driver reads rings and slots with plain loads. Bridge
  swaps words on the way, so there the card writes little-endian. MACE hands
  bytes over in address order (`mace_pci::HostMemory`), so there it writes the
  CPU's order: `Rad1::digital(.., cpu_words)`.
- The ADAT subcode record is taken as 256 bytes, like the AES one: the ring is
  the same size, the record is inferred.
- The host plays one output of a card (`Inner::heard`): the digital card's AES
  one, the analog one of the others. The others' digital outputs are silent.
- `AttachedCards` keeps the card in a list of its own: a new card kind has to
  join `is_empty`, `power_on`, `manifest`, `save_state` and `load_state` too.
- The driver's status ring is one kernel page: 128 slots (limit 0xffffc078) with
  16 KB pages, 32 (0xfffff078) on the O2 with 4 KB. The model once took only the
  first; on the O2 the inputs then started, but IRIX saw no position move, so the
  Audio Panel's meters stayed still and nothing could be recorded.
- "RAD UST not incrementing" at boot is harmless (`irix/delay-loop-calibrated-cold.md`).
  `Inner::ust_check` keeps it away: the second UST read after a reset waits up to 10 us
  for three ticks. Later reads do not wait, so stamps are as they were.
- "RAD thread held off for more than 32 mS" on the O2: every one of the ring's 32
  slots was new when the driver looked (`rad_update_subsys`), so its thread had not
  run for a whole ring. The driver stops and restarts the status feed itself. Many
  on 2026-12-29 under GL load, none idle: a CRIME status read held the CPU for up to
  20 ms (`ip32-headless-irix-panics.md`, "Sliced").
- **AES3 and ADAT output clock.** Bits 31:29 of 0x54 and 0x50 name it: generator 0
  to 3, 4 and 5 the receivers'. The driver takes whichever generator is free, so it
  is not always 2 and 3. Fixed there, the output ran at 44.1 kHz with IRIX at 48:
  a tone of the guest's own was steady, one passed on from an input crackled.
- Do not read guest RAM with `mem` in a loop while sound plays: each one stops the
  CPU (`pause`). `phys mem`, a word at a time, and `audio status` do not.
