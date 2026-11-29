# Subtitles

Subtitles and captions for a radio call. `radio` plays [radio.wav](radio.wav) with
[radio.subtitles.json](radio.subtitles.json) as its `Subtitles`: two lines, each with its
speaker, and a caption, a line that describes a sound for players who can't hear it.
Two `SubtitleDisplay` labels show what is playing: `subtitles` at the bottom, with speaker names
and no captions, and `captions` at the top, with captions and no names. [calls.jsonl](calls.jsonl):

1. 36 ticks in (0.6 s), `subtitles.get` lists the pilot's line and the alarm's caption, and each
   label shows what its settings let through: `Pilot: Tower, we have lost an engine.` and, with
   captions, `[Alarm beeping]` under the line.
2. At 1.75 s the tower answers while the alarm still sounds, so `captions` has two lines.
3. Turning `speaker_names` off drops `Tower: ` at the next tick.
4. `subtitles.check` reads every subtitles file in the project, [briefing.vtt](briefing.vtt)
   too, and flags what is hard to read: the radio call is clean, but the briefing's line is long
   and fast, and its caption shows for half a second.

- `Subtitles.file` takes `.subtitles.json`, SubRip `.srt` and WebVTT `.vtt` files. In `.srt` and
  `.vtt` files, a cue in brackets or parentheses is a caption and a `<v Name>` voice span names
  the speaker.
- Lines show while their sound or `Video` plays between their `start` and `end`, translated
  into the world's language when the project has translations for them.
