# Hachi Studio

An 8-track recorder with clip-based, non-destructive editing, built with C++ and JUCE.

## Features

- **8 tracks** with arm, mute, solo, input monitoring (off / auto / on), and an input: a mono channel, or a stereo pair set up under **Audio Settings > Stereo input pairs** (recording the master mix isn't back yet since the move to Tracktion)
- **Clips, non-destructive.** Every recording pass is a clip pointing at its own WAV. Move, trim, split, fade, change gain, delete, cut/copy/paste and duplicate, with undo/redo. Recording over existing audio trims what's underneath and never touches the file.
- **Punch in/out.** Drag a range on the lower strip of the ruler (a new range starts as a loop), switch it to Punch, press Record. You get one bar of pre-roll, and capture starts and stops on the exact sample.
- **Live guitar and input monitoring.** With playback stopped, switch monitoring to On, or arm an audio track with Auto monitoring. Hachi temporarily targets a 32-sample device buffer, keeping smaller buffers and using the next supported size when needed. The smaller buffer stays active during playback and recording. Turn monitoring off and stop to restore the previous size. Manual device changes take precedence. In **Audio Settings**, choose **Monitor buffer** at 64 or 128 samples for more headroom, or Manual to keep the device setting. If the driver reports a dropout at 32 samples, Hachi offers 64 when stopped if supported and within your normal buffer size. Loopback shows a saved round-trip measurement for the current device, rate and buffer from `Loopback.txt` beside `Settings.xml` (one sweep result per line, e.g. `PASS Scarlett Prysm 44100 Hz 32 frames 6.531 ms`). Without a match, Device I/O shows the driver estimate. Graph shows the processing delay reported for the mix. For guitar, use wired headphones on the input interface and turn off its direct monitor to hear just the processed signal. If Graph is high, check pitch correction, noise reduction and lookahead effects across the mix.
- **Latency compensation.** Takes are shifted by the device's input + output latency, so overdubs line up with what you heard.
- **Tempo grid** with bars/beats ruler, snapping, metronome and count-in. The metronome icon toggles the click and the count-in icon toggles the recording lead-in. In the Tempo popup, **Record only** limits the regular metronome to takes. **Count in recording** and **Count in playback** independently add one bar of clicks before starting from stop.
- **Tuner.** Click the tuning fork and play a single note into an armed audio track. The tuner shows the clearest pitch from the armed inputs, with its note, frequency, and cents from standard tuning. It works with input monitoring off. Drag an edge or corner of its window to make it bigger.
- **Tempo popup.** Click the tempo button in the toolbar for the tempo (drag, double-click to type, -/+, halve/double, Up/Down arrows), tap tempo (the Tap button, or the space bar while the popup is open), the time signature, and MIDI clock out: turn it on for any MIDI output and it follows the transport and tempo
- **Mixer.** Each track's EQ is drawn: a curve over a live spectrum of the track, with a handle for the low cut, one for the bell and one for the high cut. Drag a cut across (to its edge to switch it off), drag the bell across for frequency and up or down for gain, and use the mouse wheel for its width. Double-click a handle to reset it, or click the graph elsewhere for a larger view. Beside the fader, **Main** switches the direct output, and the **B1** and **B2** knobs are the stereo post-fader sends: they start at zero (off), and turning one up sends the track to that bus. Main is on by default. Bus 1 has a bypassable vintage spring reverb (**DECAY**, **DAMP** and **WET**; songs made with the old reverb keep their settings) and can feed Main directly or pass through Bus 2. Both buses have their own inserts, mute and solo, faders, and stereo meters. Soloing a bus plays only what goes through it (the tracks still feed it, but their direct sound is cut unless they're soloed too). Bus 2 always feeds Main.
- **Bus Crossover.** Add it to a channel from the mixer insert menu and set the crossover frequency. **B1** sends the highs and **B2** sends the lows. Both sends are post-fader, and their levels and on/off state stay on the channel strip. Main stays full-range. Bypassing the insert restores full-range sends.
- **Resizing.** Drag the edge above the mixer or piano roll to make the panel taller or shorter (double-click it for the usual height). Each keeps its own height. A short mixer puts its knobs away, leaving inserts, mute, solo and faders. The windows of Hachi Studio's own effects and instruments resize too: drag an edge or corner and the controls grow or shrink with it, at a size remembered for each effect. Third-party plugin windows resize if the plugin allows it.
- **Bounce.** **File > Bounce Tracks** (Cmd+B) mixes the tracks you tick down to one stereo clip, with their instruments, EQ, effects, faders, pans, automation and buses. MIDI tracks render to audio. It can go to any track, including one of those being bounced. The destination's clips are replaced and it becomes a plain audio track, since its settings are in the bounce already. The other source tracks are muted, or their clips cleared. The master's effects and fader aren't included, as the bounce still plays through them. Undo takes it all back in one step.
- **MIDI tracks.** Right-click a track's name to make it a MIDI track (while it has no clips). Pick its instrument (any VST3/AU instrument) where the input selector was. Arm it and record from any MIDI keyboard; new takes replace what they're recorded over, like audio. Right-click an empty spot on a MIDI track and choose **Add MIDI Clip** for a one-bar clip (drag its right edge to make it longer), or double-click the spot to add one and open it. Double-click a MIDI clip to edit its notes in the piano roll (click to add, drag to move, drag the end to resize, double-click to delete; use the grid selector for 1/2 through 1/32 notes or hold Cmd for free placement). MIDI clips move, trim, split and delete like audio clips.
- **Piano roll editing.** Click a key at the left to hear it on the track, playing or stopped, and drag to run over other keys; the note goes to the track's instrument or MIDI output, as the clip's notes do. Right-click a note for Copy, Paste, Delete and Quantize. Right-drag to select several notes, or hold Shift to add to the selection. Paste preserves note spacing and velocity. **Q** quantizes selected note starts to the current grid. The lower lane shows **Velocity** or a MIDI **CC**. Drag velocity bars to adjust dynamics. Click or drag to edit CC points, and right-click a point to delete it.
- **Drum editor.** On a track with the Drum Sampler, double-clicking a MIDI clip opens drum steps instead of the piano roll: a row per pad, over the whole clip. Click a step for hit, accent, flam, ghost and none, or right-click it for any hit type, a **Roll** (2 to 8 hits) and its **Ramp** (even, fade, swell). Choose 8, 16 or 32 steps a bar; that changes only the grid. **Swing** makes every second step late (67% is a triplet feel) and moves the clip's notes with their steps. Hits that aren't on the grid, or at a velocity of their own, show in cyan where they were played, and stay as they are until you edit that step. Clips placed from a drum pattern open with its hit types. Extend the clip for more steps. **Piano Roll** and **Drum Editor** switch between the two.
- **MIDI panic.** **Transport > MIDI Panic (All Notes Off)** silences stuck notes: every instrument (Hachi Studio's own and plugins) gets all-notes-off, and every hardware MIDI output gets all-notes-off and sustain pedal up on all 16 channels.
- **Punch and loop.** The range button (P) steps through Off, Loop and Punch; drag on the lower strip of the ruler to set the range, which turns Loop on. Punch records only inside it. Loop repeats it, and recording in a loop works like a looper: start from stop and recording begins at the loop start (start while playing and it waits for the next pass); each pass is retained and the last complete pass is selected; press R again and recording stops at the end of the pass while the loop keeps playing, so you can arm the next track and add another layer. MIDI tracks overdub each pass into the same clip.
- **Audition takes.** When you record over audio, Hachi keeps the previous audio as an alternative take on each overlapping section. Select the section or a loop-recorded clip and click the left or right half of **Take n of N** to step through performances at the same timeline position. On narrow clips, right-click and use **Choose take**. Save As copies every alternative.
- **Restore take here.** Right-click an audio clip or empty space on an audio track. When other recordings played at that point on that track, **Restore take here** lists the matching files and their starting offsets. It restores only the overlap with the clicked clip or gap. **Cmd+Z** undoes the restore. The song remembers placements after clips are moved or deleted, and Save As copies the available recordings. Earlier projects start with their surviving clips and saved takes. Files without placement information can still be imported manually with **Cmd+I**.
- **Song sections.** Draw a range in the punch strip, then click the section lane below it to name the range. Click a named section to locate its start. Right-click for **Duplicate**, **Remove section label**, or **Name selected range**. Duplicating inserts the whole range across tracks, including rests, MIDI, and automation. Undo restores the arrangement in one step.
- **Songwriting.** Click **Show songwriting** beside the section lane to show the Chords and Lyrics rows. Double-click a beat to add an entry or double-click an existing entry to edit it. Each lyric entry is one line at its beat. Lines take only the width of their text and overlapping lines stack in beat order. Drag a lyric by its handle to move it to another beat. Right-click to add, edit, remove, or copy a line. Paste clipboard text at a beat to add a new line. Lines sharing a beat can also move up or down or merge with the line above or below. Entries follow the tempo, save with the project, and copy with duplicated sections. Switch **Preview** on to hear a short tone when you click a supported chord symbol. Drag a chord along the Chords row to move it to another beat (onto another chord, it takes that chord's place; Undo puts it back). Drag a playable chord symbol down onto an empty spot on a MIDI track to create a MIDI clip. Dropping it onto an empty audio track asks to convert that track to MIDI first. The clip holds the chord until the next symbol, or for one bar if it is the last symbol. Collapse the view to show just the section labels.
- **Audio to MIDI.** Right-click one audio clip, choose **Audio to MIDI**, then pick a mode and destination. **Mono** works best on an isolated melody. **Poly (experimental)** looks for up to four notes in clean, sustained chords. It can miss octaves, close intervals and quieter voices, or mistake overtones for notes. The detector reads the trimmed audio before effects, using the louder stereo channel per frame. It creates an editable MIDI clip at the same position and leaves the recording in place. Empty audio tracks marked for conversion become MIDI tracks. Undo reverses the operation.
- **Detect Chords.** Select audio or MIDI clips, right-click one and choose **Detect Chords** to write the chords they play together into the Chords lane. Audio is analysed by its spectrum and MIDI by its notes, and drum tracks are skipped. Chords change on beats and last at least half a bar. They're named as triads (major, minor, dim, aug, sus4) or 7, maj7 and m7, favouring the chord whose root is in the bass. Gaps carry the chord on, and N.C. marks a stretch with no clear harmony. Chords already under the clips are replaced, and one Undo puts them back.
- **Lyric Editor.** Open the editor below the chord preview button. Write one line per line break and use blank lines to separate stanzas. Drag a line by its handle to copy it onto a beat in the Lyrics lane. **Import Timeline** collects all timeline lyrics in beat order and offers to append them to the draft or replace it. The draft saves with the project. **Export Text** writes a UTF-8 lyric sheet with the project title and the entire draft.
- **Keep what I just played.** Select and arm an audio or MIDI track. When its input has buffered a performance, the command appears beneath the project name and is enabled in the Transport menu. It recovers recent input onto that track and can be undone.
- **MIDI devices.** **File > MIDI Settings...** lists the MIDI inputs (on/off, with a light that flashes on incoming notes) and outputs (on/off, MIDI clock, MMC, MIDI timecode, and a delay in ms to line a device up with the audio). Devices show up as they're plugged in. Each MIDI track's instrument button picks its **MIDI input** (all inputs or one device), **channel** (any, or 1-16), and **MIDI output**: send the track's notes to a hardware synth instead of the instrument, or as well as it (**Instrument Plays Too**). Routing is saved with the project.
- **MIDI assign.** Every plugin window has a **MIDI Learn** strip at the top. Click it, touch a control in the plugin, then move a knob or fader on your MIDI controller: that controller now moves the control. Learn stays on for the next one until you click it off. The **MIDI** button lists the plugin's assignments; click one to remove it. A controller moves one parameter, assignments are saved with the project, and each change is an undo step.
- **Bluetooth MIDI.** On macOS, open **File > MIDI Settings > Bluetooth MIDI…** and connect your Bluetooth Low Energy MIDI device. Close the pairing window and switch its MIDI ports on in the device list. On systems without a pairing button, MIDI ports exposed by the operating system or a Bluetooth MIDI bridge appear in the same list.
- **Mackie Control.** Put your controller in **Mackie Control / MCU** mode. In **MIDI Settings**, switch on its input and output, then select both under **Mackie Control**. The input carries transport and mixer commands for the eight tracks. The output sends motor-fader, LED, meter and display feedback. Use dedicated controller ports so instrument MIDI can travel through its own ports. The port choices are saved on this machine.
- **Guitar and Bass Guitar.** Right-click an audio track header and choose **Guitar** or **Bass Guitar**. Click the track’s new button to reopen its six-pedal board. Pick one of 55 rigs per instrument across eleven genres (Rock, Metal, Punk, Soul, Jazz, Funk, Post-Rock, Indie, Shoegaze, Surf & Dub and Country), drag the knobs, and click the metal footswitches to bypass individual pedals. The signal flows through a **noise gate**, envelope filter, compressor, drive, modulation, delay, hall reverb on guitar or a limiter on bass, a speaker **cabinet**, then a **mix EQ**. The strip above the pedals holds the gate's threshold and release and the cabinet choice (Drive's four modelled cabinets and nine Nave IRs). The drive and modulation pedals have a type menu on their face: swap the drive voice, or the chorus for a flanger, phaser, vibrato or tremolo. Each rig sets the mix EQ the way an engineer finishes that genre: a high-pass and low-pass, a mud cut, presence or growl, and on high-gain sounds dynamic bands that only cut palm-mute woof and fizz when they flare up. Switch it off or open it with **Mix EQ** and **Edit EQ**. The four regular inserts remain available. The standalone **Envelope Filter** insert offers six sounds including Default, and **Cabinet** is also an insert of its own.
- **Automating a rig.** Click **A**, choose **Pedalboard → Preset** on an automation lane, then click the lane to choose a sound for a block or from that point onward. While the lane contains automation, the board’s preset menu writes changes at the playhead. Clear automation to restore manual switching.
- **Automation lanes.** Each track has four lanes, shown one at a time in a row under its clips that's as tall as they are; its **A** button shows or hides the row. The four names beside it are tabs: click one to show that lane, and click the shown one to choose what it controls: volume, pan, the bus sends, EQ, or any control of the track's instrument and plugins. Or right-click a control in one of Hachi Studio's effect windows and choose **Add to Track Automation > Lane 1-4**. Putting a control on a lane that already has drawn automation asks first, because the old curve is deleted (Undo brings it back), so everything automated is always on a lane. A knob's lane is a curve with the knob's own taper and units (a cutoff lane runs 20 Hz to 20 kHz like the knob): click to add a point, drag to move it (snaps to the grid, and to the knob's steps; hold Cmd for free time), double-click to delete it. A control with states, like a filter type, a delay division or an on/off switch, has a lane of named blocks instead, and it only ever holds one of its states: click a block to choose its state (for the whole block, or from where you clicked), drag a change to move it, and double-click a change to remove it. A lane dims when its control does nothing with the effect's current settings. Right-click a lane to clear it, choose another control, empty it or hide the lanes. Faders and knobs follow the automation during playback, and the export includes it. Songs from before lanes put their automation on lanes when opened.
- **Plugins (VST3 and AU).** Each track, stereo bus, and Main has four pre-fader insert slots. Click **+** to add a plugin, click its slot to open the editor, click the power button at the slot's right to bypass it (it dims) or turn it back on, drag it up or down to change the order, or right-click to bypass, move or remove it. **File > Plugins...** scans in a separate process.
- **Hachi Studio's own effects.** The **+** menu lists them above the plugins: **Gate** (choose a **Key Source** to let another track or bus open it, e.g. a drum track rhythmically gating a pad), **Compressor** (its **Key Source** can be any other track or a bus, so a kick can duck a bass, even a muted one), **Limiter** (with true-peak detection, for Main), **Drive** (overdrive, distortion, fuzz and tube, with four filter-modelled cabinets, nine Nave cabinet IRs, or a user impulse response WAV), **Delay**, **Chorus** (CE-2, Juno I, II and I+II, and Dimension 1-4 styles), **Doubler** (double-tracks a voice with 1, 2 or 4 late, detuned copies that drift in time like a second take, spread across the stereo field, with low and high cut to sit them behind the lead), **Reverb** (room, hall, plate, chamber, cathedral and ambience spaces with pre-delay, size, decay, diffusion, tone, modulation and width, plus **Shimmer**, which pitches the tail up or down an interval as it repeats), **Spring Reverb** (a vintage two-spring tank per side, with the chirping boing and drip of an amp's reverb: decay, tone, wet and dry), **Auto Pan**, **Filter** and **Pitch Shifter**. Their windows dim controls the current settings don't use. Imported impulse responses and samples are copied into the project.
- **Delay pitch shift.** Choose **Cents** or **Semitones** and set the pitch up or down by up to 100 cents or 12 semitones. **Pitch Mix** blends normal and shifted repeats, while **Mix** blends the whole delay with the dry input. **Scale Snap** moves the shifted repeat to the nearest note in the selected key and scale. It tracks one pitch at a time and works best with single-note material.
- **Hachi Studio's own instruments.** A MIDI track's instrument menu lists them above the plugins: **Analog Synth** (a Juno-style polysynth with saw, pulse/PWM, sub and noise, the high-pass switch, resonant filter, envelope, LFO and chorus, which in **Mono** plays SH-101-style leads and basses with glide), **Drum Sampler** (16 pads played from C2 up (MIDI notes 48–63). A new Drum Sampler loads Acoustic. Choose Electronic / Dance or Empty Kit from the kit menu, or drop your own sounds on individual pads. Each pad has live Pitch and independent Bus 1 and Bus 2 sends. Pad sends follow pad level and pan and tap the sampler before the track inserts and fader) and **Sampler** (plays one sound up the keyboard: load a file, or pick an input and press **Record**; **Find Root** hears the note it was played at). On a MIDI track the **+** menu also offers the **Arpeggiator** (up, down, up/down, random, as played or chords, in time with the song, with octaves, gate, swing and latch), which goes ahead of the instrument. Its Rhythm menu adds Offbeat, Tresillo (3+3+2) and Charleston (hits on steps 1 and 4 of eight). Rate sets the length of each step. In Chord mode, Bass / Chord alternates the lowest held note with the remaining notes on successive hits.
- **Stereo Utility and Transient Shaper.** Add Stereo Utility before a compressor for input trim, stereo width, channel swap, single-side recovery, polarity inversion or mono sum. Transient Shaper adjusts attack and sustain independently with a stereo-linked detector.
- **Dynamic EQ.** Select a bell band in EQ, raise Max Cut and lower Threshold to reduce that frequency when it gets loud. Zero Max Cut gives the original static response. The EQ's **Master:** presets use it on Main: **Gentle Polish**, **Tame Harshness**, **Control Low End**, **De-Ess Mix**, **Loud & Bright** and **Vocal Forward** each boost or cut gently, and let dynamic bands turn down mud, boom, harshness or sibilance only when it pokes out.
- **Pitch Correct.** Add it to a vocal track and set Key and Scale. Speed sets how quickly a note is pulled into tune: Instant gives the hard, stepped effect, 50–100 ms sounds natural. Amount sets how much of the way it goes. The window shows the note it is tuning to and how far it is pushing. Presets: Natural, Tight Pop and Hard Tune.
- **Guitar strums.** In Arpeggiator Chord mode, Stroke selects together, down, up or alternating strokes. Strum Time spreads the held notes across each hit and adapts to short gates.
- **Arpeggiator ties.** The Ties row has a switch for each of the eight steps (the same cycle as Rhythm). A tied step plays nothing new: it holds the note or chord before it, and Gate applies at the end of the held note. A tie can carry a note over a rest of the rhythm; with nothing sounding before it, the step plays as usual.
- **Factory sounds.** In Sampler, choose Upright Piano, FM Electric Piano, Harpsichord, Strings or Finger Bass under Sound. Each plays the recording nearest the key you press, with a soft and a loud layer for the pianos and strings (three for the electric piano). The pianos and bass come from FreePats, the harpsichord from the Versilian Community Sample Library, and the strings (cellos, violas and violins across the keyboard) from VS Chamber Orchestra 2 Community Edition. User Sample selects the loaded or recorded sound. Original credits and CC0 terms are in ThirdParty/factory-keys.
- **Loudness meter.** The mixer's LOUDNESS panel, beside Main, shows momentary, short-term and integrated loudness in LUFS (ITU BS.1770, gated), the highest peak, a vectorscope and a phase meter. Integrated and Peak start again each time you press Play; click the numbers to start them again by hand. The **MONO** button on the Main strip lets you hear the mix in mono to check it on one speaker; it only changes what you hear, and bounces stay stereo.
- **Presets.** Hachi Studio's own effects and instruments have a preset strip at the top of their windows. Click the name for the list: **Factory** presets (every one starts with **Default**, which resets the controls) and then **Yours**. The arrows step through them, and a **\*** after the name means you've changed something since loading it. **Save** keeps the change to your preset (or asks for a name if it's a factory one); the menu also has **Save As...**, **Rename...**, **Delete** (moves it to the Trash) and **Show Presets Folder**. Your presets are on this Mac, so every song has them: one file each in `~/Music/Hachi Studio/Presets/<effect>/`. Drum Sampler kits, Sampler sounds and Drive impulse responses are copied beside the preset, so it works in any song. The Sampler's factory presets shape the sound you've loaded rather than replacing it. Loading a preset is one undo step.
- **Drum Patterns.** Open **Patterns** in the Drum Sampler to program one of eight slots of 16 to 64 steps, at 8, 16 or 32 steps a bar. Set the length in steps and the **Swing** (how late every second step is; clips placed from the pattern keep it) and use the step-range menu to move between pages. Click **Preview** while the song is stopped to loop the slot through the current kit at the project tempo. Switch to **Pads** during preview to shape the kit, and use **Stop Preview** there when finished. Drag a filled slot onto a MIDI track to place an editable MIDI clip. With a Drum Sampler track selected, **Drums** in the toolbar opens its Patterns tab. Slots save with the project, and each drop makes an independent copy.
- **Projects** are folders (`project.hachi` + `Audio/`). Opening one at a different sample rate converts it. Hachi Studio was called 8track (and before that 4track). Songs saved by them still open: a converted `project.hachi` is written beside the old file, which is kept. The first time it opens, Hachi Studio copies 8track's settings and presets, and renames its songs folder from `8track-projects` to `Hachi Studio Projects`. A song's **artist** is saved with it: fill it in when you first save the song, or use **File > Set Artist...**. Click the song's name at the top left to change its name (which renames its folder) and its artist: choose one of the artists you have songs by, or **Add New Artist...**. **File > Open Recent** lists the last ten songs, and **File > Artists** has every song by artist: the ones in `~/Documents/Hachi Studio Projects` (directly, or one folder down), and any elsewhere you've opened or saved.
- **File > Export Audio...** (Cmd+E) renders the mix offline, including the reverb tail. Choose WAV (16-bit or 24-bit PCM, or 32-bit float) or MP3 (64–320 kbps), then choose where to save it.

## External Instrument tracks

Right-click a track header and choose **External Instrument**, then set **MIDI Output** in that track’s instrument menu. One arrangement lane controls one hardware port. Use **MIDI 1–16** in the sequencer to switch the lane and piano roll between parts. Clips on different parts can overlap and play together. Note, velocity, and CC editing use the same tools as other MIDI clips. Arrangement edits apply to the part shown in the lane; the lane also shows every part's clips as thin stripes in their channel's colour.

- **Arranger** shows all 16 parts' clips, one lane per channel, with the arrangement's ruler, playhead, loop range and snap. It edits the arrangement directly, so there's nothing to export. Drag clips to move them (onto another lane to change their channel; Cmd-drag copies), drag an edge to trim, and Alt-drag a right edge to repeat the clip. The **Draw** tool draws new clips, the **Split** tool cuts a clip where you click, and **Join** merges clips on a channel. Double-click a clip to edit its notes, or an empty lane to add a one-bar clip. Each row's **R** arms that channel; any number can be armed at once. Cut, Copy, Paste at Playhead, Duplicate, Delete, Split at Playhead (S) and Join (Cmd+J) work as in the arrangement.
- **MIDI Mixer** sets volume (CC 7), pan (CC 10), expression (CC 11), mute, and solo per part. Click **CC** to show the seven controller knobs and a MIDI velocity meter on each of the 16 channels, then **Mixer** to restore the channel strips. Each row has a MIDI source selector, defaulting to **All Inputs**, a record arm, and **Overdub** or **Replace**.
- **Route by incoming MIDI channel** sends incoming channel 1 to part 1 and so on. Multiple armed parts can record at once. With it off, the selected part and any armed part accept all incoming channels from their chosen sources. Arm that part and use the transport’s Record button.
- **Patches** loads the same JSON file as MIDI Control. Select a patch by name or enter Bank MSB, Bank LSB, and Program directly. The list is shared across the instrument’s parts, and each part saves its own address and send switch.

To change a populated External Instrument track back to MIDI, Hachi keeps the selected channel’s clips, or the only populated channel if there is just one. Changing to audio removes all MIDI clips. Hachi asks for confirmation before discarding clips, and Undo restores the external track and its clips.

## MIDI Control patch lists

On a MIDI track, choose your keyboard under **MIDI Output** in the track header and add **MIDI Control** from the mixer’s **+** menu. Set MIDI Control’s **Channel** to the keyboard part’s receive channel. In MIDI Control, click **Load...** and open the instrument’s JSON patch list. Click the patch name or **Choose patch...** to select a patch. Hachi enables **Bank and Program** and sends Bank MSB (CC 0), Bank LSB (CC 32), then Program Change. You can still enter those numbers directly, and MIDI Control shows the matching patch name when the address is in the list.

Each MIDI Control instance can load its own list. Hachi embeds the list in the project and in MIDI Control presets, so you can move projects between computers without copying the JSON alongside them.

### JSON format

Save a UTF-8 `.json` file up to 2 MiB. Use `version` set to `1`, an `instrument` name, and a nonempty `patches` array. Each patch requires a `name` and the raw MIDI integers `msb`, `lsb`, and `program` from 0 through 127. Each address must appear once. The optional `group` string puts patches into named submenus. This example uses fictional data.

```json
{
  "version": 1,
  "instrument": "Example Keyboard",
  "patches": [
    {"name": "Studio Piano", "msb": 0, "lsb": 0, "program": 0, "group": "Pianos"},
    {"name": "Warm Pad", "msb": 2, "lsb": 5, "program": 32, "group": "Pads"}
  ]
}
```

### Prompt for creating a patch list

Click **Copy Prompt** in MIDI Control to copy these instructions. If the project has a patch list loaded, the prompt uses its saved instrument name. Attach the manufacturer’s MIDI Data List or tone table and replace `[MODEL]` with one instrument, for example **Yamaha PSR-E583** or **Casio CTK-6000**.

```text
Create a Hachi Studio MIDI Control patch list for [MODEL] from the attached
manufacturer MIDI data list or tone table. Use only rows for this exact model.
If the source is missing, ambiguous, or does not give enough information to
derive the MIDI addresses, ask me for the relevant manual or pages.

Return valid UTF-8 JSON only, without Markdown, comments, or trailing commas.
Use this exact structure and replace the example values with verified data:
{"version":1,"instrument":"[MODEL]","patches":[
  {"name":"Patch name","msb":0,"lsb":0,"program":0,"group":"Optional category"}
]}

Use the source's patch names. Each msb, lsb, and program must be an integer
from 0 to 127. MSB and LSB are the values sent on MIDI CC 0 and CC 32.
Use the raw zero-based Program Change byte. Convert a documented 1–128
program column by subtracting 1, and leave a documented 0–127 column as is.
A front-panel voice or tone number may be different from the MIDI program.
Never guess missing MSB or LSB values, including assuming zero. Use a shared
bank value only when the manufacturer documents that it applies to the row.
Use group only for a source category or bank name. Keep the source order
and include one entry per unique (msb, lsb, program), preferring the official
name if the source lists aliases. Do not invent patches.
```

## Keyboard

Open **Help > Keyboard Shortcuts** with **F1** or **Cmd+/** to search the current shortcuts. Click the arrangement, piano roll, or a songwriting lane to give it keyboard focus. Text fields keep their normal editing keys.

In the **piano roll**, Left/Right moves selected notes by a grid step, Up/Down transposes by a semitone, and Shift+Up/Down transposes by an octave. Cmd+D duplicates the selected notes, and Q quantizes their starts. In **songwriting**, Left/Right moves the lane cursor by a beat, Return adds or edits an entry, and Delete removes the selected chord or lyric. Cmd+X/C/V uses the text clipboard, and Esc returns focus to the arrangement.

### Arrangement and transport

| Key | Action | Key | Action |
|---|---|---|---|
| Space | Play / stop (stop returns to where you started) | R | Record / stop recording |
| Return | Go to start | ← / → | Move playhead by grid step (Shift: by bar) |
| S | Split selected clips at the playhead | Delete | Delete selected clips |
| P / L | Range off → loop → punch / loop on-off | I / O | Set range start / end at the playhead |
| C | Metronome | X | Show/hide mixer |
| = / - / Z | Zoom in / out / to fit | Cmd+Z / Shift+Cmd+Z | Undo / redo |
| Cmd+S / Shift+Cmd+S | Save / Save As | Cmd+O / Cmd+N | Open / New |
| Cmd+I / Cmd+E | Import audio / Export audio | Cmd+, | Audio settings |
| Cmd+X / Cmd+C | Cut / copy selected clips | Cmd+V | Paste at the playhead, on the selected track |
| Cmd+D | Duplicate selected clips straight after themselves | | |

Hold Cmd as you start dragging a clip to copy it. Dragging a selected clip copies the whole selection. Copies follow the grid and can move to compatible tracks. Press Cmd after starting a move to bypass snap, or hold it while trimming.

Mouse: drag a clip to move it (to other tracks too), drag its edges to trim, drag its top corners to fade, click the **+** in its bottom-right corner (shown when you point at it or select it) to put a copy straight after it, and right-click for more. With several clips selected, **+** copies them all. Drag on empty space to draw a rectangle: it selects every clip it touches (Shift adds to the selection), and right-click a selected clip for **Join Clips** (Cmd+J; each track's selected clips become one clip, so two 2-bar clips make one 4-bar clip; audio is rendered with its gain and fades into a new file, MIDI notes are merged. With one clip selected it's **Join with Next Clip**), **Normalise** (sets each audio clip's gain so it peaks at 0 dB; the file isn't touched), **Transpose** (MIDI: ±1 semitone or octave), and cut / copy / duplicate / delete. These are in the clip right-click menu too. Cmd+scroll or pinch to zoom, or drag either end of the scroll bar's thumb at the bottom (the other end of the view stays put; double-click the thumb to see the whole song). Drop audio files onto a track to import them.

## Running larger sessions

Use **File → Instrument Freezing** while stopped to render the selected instrument or all
eligible instruments to temporary audio. The track header shows **Frozen**. The original
MIDI notes and instrument stay in the song. The channel EQ, audio inserts, sends and
fader remain live. Choose **Unfreeze Selected Instrument** to play the instrument live
again. Editing the part, changing its instrument settings, arming the track or turning
monitoring on also restores live processing.

**Auto Freeze While Stopped** is optional and starts off each session. After about 15 seconds
without project changes while stopped, Hachi renders one eligible part at a time, skipping the
selected track. A render can take a while. Manually unfreezing turns automatic freezing off.
Tracks need MIDI notes and an enabled instrument first in the chain. Armed tracks, always-on
monitoring, external MIDI tracks and tracks receiving other tracks are excluded.

Analog Synth uses six voices in Mono and keeps ten available for polyphonic patches.
Existing mono patches can sound a little different. Hachi keeps chorus, filter and reverb
tails running after notes end, then skips quiet processing. Hiss & Hum keeps the synth awake.

## Building

Requires CMake 3.22+ and clang 16 or newer: Tracktion Engine uses C++20 features that Apple clang 15
(Xcode 15) can't compile. Xcode 16, or Homebrew's LLVM (`brew install llvm`), works. Tracktion Engine
is a git submodule and brings the JUCE version it needs (9.0.5):

```bash
git submodule update --init tracktion_engine
# Tracktion's JUCE submodule uses an SSH URL; this fetches it over HTTPS instead:
git -C tracktion_engine config submodule.modules/juce.url https://github.com/juce-framework/JUCE.git
git -C tracktion_engine submodule update --init modules/juce
# Hachi Studio's changes to Tracktion and JUCE (input observers, plugin windows, and more):
git -C tracktion_engine apply ../patches/tracktion_engine.patch
git -C tracktion_engine/modules/juce apply ../../../patches/juce.patch
# With Homebrew LLVM on an Intel Mac (use /opt/homebrew/opt/llvm on Apple silicon):
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=/usr/local/opt/llvm/bin/clang -DCMAKE_CXX_COMPILER=/usr/local/opt/llvm/bin/clang++
cmake --build build-release --target HachiStudio
open "build-release/HachiStudio_artefacts/Release/Hachi Studio.app"
```

Play and record with a **Release** build. A Debug build runs the audio code without the
optimiser, many times slower, so a song with a few plugins can crackle. Use a Debug build
(`-B build -DCMAKE_BUILD_TYPE=Debug`) for debugging and the tests. A build that doesn't say
which kind it is is Release.

Install LAME before configuring CMake to enable MP3 export (`brew install lame` on macOS). CMake looks for the LAME headers and library. WAV export is also available in builds without LAME.

Tests (the arrangement model, and the project and mixer against a real Tracktion Edit):

```bash
cmake --build build --target HachiStudioTests && ./build/HachiStudioTests_artefacts/Debug/HachiStudioTests
```

How much CPU each of Hachi Studio's effects and instruments takes, at its default settings and its
heaviest factory preset (build the tests in Release for this):

```bash
cmake --build build-release --target HachiStudioTests
HACHI_BENCH=1 ./build-release/HachiStudioTests_artefacts/Release/HachiStudioTests
```

To check short audio deadlines, time one plug-in at 48 kHz with a 64-frame buffer.
Omit `HACHI_BENCH_PRESET` to include all its factory presets.

```bash
HACHI_BENCH=1 HACHI_BENCH_TIMING=1 HACHI_BENCH_BLOCK=64 \
  HACHI_BENCH_ONLY="Analog Synth" HACHI_BENCH_PRESET="High Current" \
  ./build-release/HachiStudioTests_artefacts/Release/HachiStudioTests
```

Timing includes the plug-in call and any scheduling delays during it. The report gives
the 99th percentile, longest block and count exceeding the entire device buffer period.
Other tracks, mixing and device I/O also need time within that period. Run on the target
machine with other builds stopped and repeat to check for outliers.

### Linux, and the USB drive

The Linux build runs in Docker (Debian 13). It builds the app and runs the tests:

```bash
docker build -t hachi-linux Linux
docker run --rm -v "$PWD":/src -w /src hachi-linux Linux/build.sh
```

The USB drive is a bootable Debian 13 system that starts straight into Hachi Studio, full screen,
on an ordinary Intel or AMD PC. It works with Secure Boot left on, and on older PCs that boot the
BIOS way. To build it:

```bash
Linux/usb/build.sh            # makes build-usb/hachi-studio-usb.img (about 1 GB)
TEST=1 SKIP_APP=1 Linux/usb/build.sh   # rebuild the image only, then test-boot it in QEMU
```

Write the image to a USB drive of 8 GB or more with balenaEtcher. On the drive's first boot, the
space after the system becomes an exFAT partition labelled HACHI. It holds the songs, presets and
settings, and a Mac or PC can open it. The system itself is read-only, so pulling the plug can't
damage it. Recordings in progress still need **File > Shut Down...** to be safe. The recipe is in
`Linux/usb/`: `mkosi.conf` lists the packages, and `mkosi.extra/` holds the session, the
first-boot partitioning and the power-off. Each boot saves its logs (the system log, the display
server's log and the sound cards found) to the drive's Logs folder, so a PC's problems can be read
on another computer.

#### System requirements for the USB drive

These are estimates: so far the drive has run in QEMU and on one HP desktop (Intel 12th/13th gen
with an NVIDIA card).

| | Minimum | Recommended |
|---|---|---|
| Processor | Any 64-bit Intel or AMD (the app uses only the baseline x86-64 instruction set) | Dual-core from about 2012 on for a few tracks with effects; quad-core for larger songs |
| Memory | 2 GB | 4 GB or more |
| Screen | 1024×600 (the layout is designed for about 1270×640 and up) | 1366×768 to 1920×1080; 4K works, but the interface is small and costs more CPU to draw |
| USB drive | 4 GB (1.1 GB system; the songs partition needs at least 1 GB more) | A name-brand USB 3 drive of 16 GB or more; a mono track takes about 8–10 MB a minute at 48 kHz/24-bit |
| Audio | Onboard sound | A class-compliant USB interface (no driver needed on Linux) |
| Boot | UEFI (Secure Boot on or off) or BIOS, from USB | |

Not supported: Apple Silicon Macs and other ARM machines (the image is Intel/AMD only), 32-bit-only
PCs, and Audio Unit plugins. Intel Macs with a T2 chip (2018 on) boot only once Startup Security
allows external boot, and their built-in keyboard, trackpad and speakers may not work. Interfaces
that need a vendor driver won't be found.

## Source layout

```
Source/
├── Model/      Clip, Arrangement: the clip view the UI edits (lanes of non-overlapping clips)
├── Audio/      AudioEngine: Tracktion Engine, the transport, recording and the mixer plugins,
│               kept in step with the UI's Parameters
├── Project/    Project: the Tracktion Edit, undo, save/load, import, export, older-format import
└── UI/         MainComponent, TransportBar, ArrangeView (Ruler, TrackHeader, TrackLanes), MixerPanel
Tests/          Unit tests (juce::UnitTest)
```

Audio, recording and mixing run in [Tracktion Engine](https://github.com/Tracktion/tracktion_engine)
(GPLv3). Each mixer channel uses Tracktion plugins for EQ, inserts, the fader, and stereo sends.
Two dedicated tracks handle the stereo bus returns. Clip edits are made on an `Arrangement` copy
and written back to the Edit as one undo step.

## Third-party code

- [Tracktion Engine](https://github.com/Tracktion/tracktion_engine) and [JUCE](https://juce.com) (GPLv3)
- [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) (MIT, shipped with Tracktion): the Pitch Shifter, Delay pitch shift, and the Reverb's shimmer
- [Ultramaster KR-106](https://github.com/kayrockscreenprinting/ultramaster_kr106) (GPLv3, in `ThirdParty/kr106`): the Analog Synth's voices and the Chorus's Juno modes
- [Factory keys](ThirdParty/factory-keys) from FreePats, the Versilian Community Sample Library and VS Chamber Orchestra 2 Community Edition (CC0 1.0): the Sampler's built-in sounds
- [Factory drum kits](ThirdParty/factory-drum-kits/README.hachi.md) from Virtuosity Drums and Fugue State Audio (CC0 1.0)
- [Nave cabinet IRs](ThirdParty/nave-cabinet-irs/README.hachi.md) by Basilica Audio (CC0 1.0, in `ThirdParty/nave-cabinet-irs`): the modelled guitar and bass cabinet responses in Drive
- [CloudSeedCore](https://github.com/GhostNoteAudio/CloudSeedCore) by Ghost Note Audio (MIT, in `ThirdParty/cloudseed`): the Reverb's engine

Each folder in `ThirdParty` keeps its licence and a note of the version taken.
