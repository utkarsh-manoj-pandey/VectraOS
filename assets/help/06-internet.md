<!-- Everyday | globe | Internet | network wifi wlan bluetooth cable ethernet tethering phone browser veil privacy cookies download -->
# Internet

## Getting online

- **Cable.** Plug it in. VectraOS gets an address by itself.
- **Phone.** Connect the phone with a USB cable and switch on *USB tethering* in its settings (Android: Network, Hotspot and tethering). The phone may use its own Wi-Fi for that, so nothing has to go through the mobile network.

[Network](run:settings%20network) shows the connection. There you can also enter a fixed address or other name servers.

**Wi-Fi and Bluetooth do not work.** Every chip needs its own large driver and firmware from its maker, and VectraOS has none of them. The phone with a cable is the way around it.

## Veil, the browser

[Veil](run:browser) shows pages without running their scripts. Most articles, encyclopedias, manuals, news pages and forums can be read this way, faster and without being followed. Pages that are programs themselves, such as online banking, video sites or maps, do not work in it.

What it does for you:

- More than 200 known trackers are never contacted.
- Cookies are forgotten when you close Veil, and other sites cannot set any.
- Parts of addresses that identify you are cut off.
- The connection is encrypted whenever the other side can do it, and Veil asks before it opens a page that is not.
- Veil runs locked in: a page that attacks it can reach nothing except the folder Downloads.

Press **F9** for the reader, which shows only the text of an article.
