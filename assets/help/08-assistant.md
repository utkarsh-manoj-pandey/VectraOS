<!-- Start | robot | Vectra OS Assistant | ask question help voice command do change open remind explain -->
# Vectra OS Assistant

Write to the [assistant](run:assistant) what you want, in your own words: it opens apps, changes settings, reminds you, finds files, explains commands and answers questions about VectraOS. The launcher asks it too: press **Super**, type, and choose “Ask the assistant”.

| Say | What happens |
|---|---|
| open sheets, open Downloads, open wifi settings | It opens |
| dark mode on, volume 40, wallpaper Fjord, bigger text | It is changed, with a button to undo it |
| timer for 10 minutes, wake me at 7, remind me to call Asha tomorrow at 5 pm | Clock and Calendar remember it |
| add buy milk to my tasks, I drank a glass of water | It is noted in Wellbeing |
| how much memory is used, is my computer all right, no sound | It looks and tells you what to do |
| find my resume, my largest files, what did I download last | It shows the files |
| what does ls -la do, meaning of serendipity, how do I unpack a zip file | It explains |
| 15% of 2400, 5 miles in km, days until 25 december | It calculates |
| show Agra on the map, route from Agra to Delhi | Maps opens |

What cannot be taken back, such as switching off or emptying the trash, waits for your click. **Up** brings back what you asked before, and “yes” presses the first button of the last answer. In the terminal, `assistant --ask "how much memory is used"` prints the answer.

## What it is not

It is no language model, and it does not learn. It works with rules and with the texts of this computer, without network and without an account, and it forgets everything when its window is closed. When it does not know something it says so and offers a search on the web.
