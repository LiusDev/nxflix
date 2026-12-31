# Changelog

The section of a version becomes its release notes, and the app shows it after
updating.

## 1.3.0

- The touch screen works: tap to open, swipe to scroll, hold a poster for more
- During a film: tap for the controls, tap twice at one side to go 10 s back or on, drag along the bar to seek

## 1.2.1

- Fixed a case where no film would open until the app was started again ("loading failed")

## 1.2.0

- Search opens the console's own keyboard at once
- New subtitle font, Nunito Sans, with a soft black shadow
- Films sound louder in the hand. Change it in the settings, or with X during a film
- When the server does not allow a video, tries its other sources, then says so instead of loading forever

## 1.1.2

- Fixed: the app did not start again after an update. You will see this from the next update on

## 1.1.1

- ↑ during a film hides the controls at once, also while paused
- "My list" has a bookmark, since a plus looked like the button that exits

## 1.1.0

- "Continue watching" on Home, with your place in each title: A plays at once
- The next episode starts by itself; Y skips the end of the one before
- After three episodes without a button pressed, asks whether you are still watching
- ↓ during an episode lists the others
- "My list" on Home: add titles with X on a poster, or beside Play
- X on a poster offers details, starting over and removal
- With subtitles off, going back a little shows them for what you missed
- Audio and subtitles you pick stay for the next episodes
- Fixed: changing the audio near the end of a film could stop it

## 1.0.1

Faster and smoother; nothing looks different.

- Films start sooner: the stream is prepared while you are on the title's page
- Movies and Series are loaded ahead, so the tabs open at once
- Pictures are decoded faster, and need no second download when you scroll back
- Buttons react up to a frame sooner
- Series with hundreds of episodes scroll smoothly
- Saving your place no longer holds up the picture
- Shorter start

## 1.0.0

First public release.

- Home with a Top 10 and genre rows, Movies, Series, Genres and search with suggestions
- Hardware decoding of H.264 and HEVC, 1080p docked and 720p in the hand
- Resumes the last 30 titles a few seconds before where you stopped
- Titles with dozens of audio tracks and subtitles open quickly
- Requests are tried again when the connection fails
- Frees the memory of the player's threads on exit, which could crash the next start
- Settings page (−): default audio and subtitles, subtitle size, TV quality, updates
- Updates itself from GitHub and shows what is new
