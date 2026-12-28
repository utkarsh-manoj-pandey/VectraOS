<!-- Everyday | clock | Clock, alarms and timers | clock alarm alarms timer timers stopwatch snooze wake up world time zone city night bedside -->
# Clock, alarms and timers

[Clock and Alarms](run:clock) shows the time around the world, wakes you up, and counts the minutes for the pasta.

## Alarms

*New alarm* asks for a time, the days, a label and a sound. Without a day it rings once.

- **Sound**: bells, a harp, birds, waves, a slow piano and more. The arrow beside it plays it to you. *Begins quietly and grows louder* takes three quarters of a minute until it is loud.
- **Once more** is what the button on the ringing window offers: again after 5 to 30 minutes, or not at all.
- A click with the right button on an alarm can **skip the next one**, for a free day in between, or duplicate it.

An alarm also rings when the window is closed, and when the screen is locked: then *Later* and *Stop* stand on the lock screen. The computer has to be on. Closing the lid does not switch it off, so the alarm still rings.

## Timers

Any number of them, each with a name and a sound: *Tea*, *Eggs* or *Pasta* start one with a click. *+1* gives a running timer one more minute, *Again* starts it from the beginning. When it rings, the same two buttons are there.

## Stopwatch

The space bar starts and stops it, L takes a lap. It goes on while the window is closed. *Copy* puts the laps on the clipboard so that a spreadsheet understands them.

## Around the world

*Add a city* puts one more clock on the page. The coloured bar is the day there: blue at night, bright during working hours. Pull the slider to see what time it is everywhere in three hours, or was yesterday.

## Beside the bed

The moon symbol, or F11, shows only the time, large and in dim red. The mouse wheel makes it brighter or darker. It moves a little every minute so that nothing burns into the screen.

## In the terminal

`clock --timer 4m Tea`

`clock --alarm 7:30 mon-fri Get up`

`clock --list` shows them all, `clock --remove 2` takes the second one away.
