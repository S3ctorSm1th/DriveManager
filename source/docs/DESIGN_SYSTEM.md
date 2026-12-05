# Design system

DriveManager uses a quiet left rail and a broad stage for artwork and storage state. The console layout is designed at 1920×1080 with the first and last labels inset from the display edge. Connection, selected state and progress use a single electric-blue palette. Recognition comes from a stable selection anchor, an obvious focus boundary, and strong contrast over artwork.

| Token | Preview | Application |
| --- | --- | --- |
| Canvas | `#080E19` | Main background |
| Rail | `#0B1220` | Stable section labels |
| Panel | `#101B2B` | Storage, rows and telemetry |
| Divider | `#26354C` | Structural boundaries |
| Text | `#F0F5FF` | Primary copy |
| Secondary | `#A3B2CB` | Secondary copy and device details |
| Focus | `#9FCBFF` | Preview outline. Native adds a left or top accent and changes the selected tile fill. |
| Progress | `#4287FF` | Byte and utilization bars |
| Available | `#73DDBD` | Positive status |
| Typeface | Barlow 400/600/700 and IBM Plex Mono 500 | Desktop titles, labels and numerals. Native uses the portable bitmap text renderer. |

Artwork is loaded locally. The preview uses cover cropping, bounded PNG sidecar assets, browser lazy decoding and URL cleanup when the source changes. The native artwork worker decodes the selected item's PNG or uses a local fallback, caps decoded dimensions and buffers, and releases the previous image. The two interfaces share the palette, section names, focus treatment and copy-versus-install distinctions.

## Native layout

The native title follows the same palette at 1920×1080 with 96 px side margins. A top bar holds L1/R1 tabs (Home, Library, Files, Queue, Storage) and a gear for Settings. Home draws the selected title's artwork full screen behind a left and bottom fade, with the title, metadata chips, a primary Cross action, a space-after-copy bar and a row of titles. Focus is a white ring with a dark gap. Each screen's footer lists its controller actions with drawn PlayStation button glyphs. [Native captures](screenshots/native/)

## Controller and accessibility

| Action | Native controller | Desktop equivalents |
| --- | --- | --- |
| Switch sections | L1 / R1 | L1 / R1, Page Up / Page Down |
| Move focus | D-pad, left stick | D-pad, left stick, keyboard arrows, Tab |
| Open / confirm | Cross | Cross, Enter, click |
| Back / cancel | Circle, depending on focus | Circle, Escape |
| Search | Options, then select text with arrows and Cross | Search field |
| Grid or list | Triangle in Game Library | Grid/List button |
| Sort | Square in File Manager and Library | Sort selector |
| Fast scrolling | L2 / R2 in File Manager and Library | Scroll or the directional controls |
| Sample multiselect | Desktop sample feature | Square or Space |
| Move / remove waiting copy | Square / Triangle in native queue | Move / Remove buttons |

Views put focus or selection on an explicit row or tile and describe quantities with text alongside visual status. Desktop respects reduced-motion preferences, uses descriptive control labels and exposes progress via ARIA. Native typography is ASCII-oriented in this build.

## Design skill references

The six requested skills were not installed in the selected environment. Their upstream `SKILL.md` files were read before UI authoring. UI/UX Pro Max informed visible focus and TV-scale interaction. Impeccable's Operate guidance informed hierarchy and predictable actions. Frontend Design and Taste informed consistent edges and selective use of cinematic imagery. Web Design Guidelines informed focus, labels and reduced motion. Find Skills provided the discovery method.

[UI/UX Pro Max](https://github.com/nextlevelbuilder/ui-ux-pro-max-skill/blob/main/.claude/skills/ui-ux-pro-max/SKILL.md) · [Impeccable](https://github.com/pbakaus/impeccable/blob/main/.agents/skills/impeccable/SKILL.md) · [Frontend Design](https://github.com/anthropics/skills/blob/main/skills/frontend-design/SKILL.md) · [Taste Skill](https://github.com/Leonxlnx/taste-skill/blob/main/skills/taste-skill/SKILL.md) · [Web Design Guidelines](https://github.com/vercel-labs/agent-skills/blob/main/skills/web-design-guidelines/SKILL.md) · [Find Skills](https://github.com/vercel-labs/skills/blob/main/skills/find-skills/SKILL.md)

## Desktop captures

[Dashboard](screenshots/01-dashboard.png) · [Game Library](screenshots/02-library.png) · [Sample transfer](screenshots/03-transfer.png) · [Storage Analytics](screenshots/04-analytics.png)
