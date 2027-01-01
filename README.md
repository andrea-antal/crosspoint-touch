# Crosspoint Touch

**A faster, easier Library for the Xteink X4 Pro.** This is my personal fork of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) 2.1.0, the open-source e-reader firmware.

I have a large digital library, and was frustrated with the library view only showing less than 10 titles in one screen on a small device like the Xteink X4 Pro. Initially, I tried to use smaller text, which gained me a whole extra title on the screen.

Well then, a redesign it is!

I knew what I wanted:

- Default library view would be by Title, not Recents (as in the UI, the most recent book was one click before library view anyway)
- I _hated_ the long press to search by letter on stock Crosspoint Reader. I don't mind a long press on a mobile screen with haptic feedback, but a long press on an e-ink screen was not my jam. So I wanted a quick tap to get to a smaller section of titles, sorted by letter. I recognize this is useful for English, but not so much for non Latin-alphabet based languages.
- I was missing view by cover, so I decided 4 per screen in the Library > Recent tab was most fitting
- Since I have a sizeable library, I also added a 'Surprise Me' feature to display a random selection, and let me either open it or roll for another. I'm enjoying this one a lot.

| Jump to a section | Browse by cover | Get a surprise |
|:---:|:---:|:---:|
| <img src="docs/images/touch/title-page-buttons.png" width="240" alt="Title list with five large letter buttons, A-G to U-Z, down the right side"> | <img src="docs/images/touch/recent-covers.png" width="240" alt="Recent tab with four book covers in a grid"> | <img src="docs/images/touch/surprise-me.png" width="240" alt="Surprise Me screen with one large cover and the buttons Open and Another"> |

## What is different

- **Page buttons:** up to six large buttons jump through the Title and Author lists.
- **Device buttons:** in the Title list, Left and Right turn a whole page.
- **Cover grid:** Recent shows four covers at a time. Swipe for more. A book without a cover gets one made from its title.
- **Surprise Me:** tap the dice for a random book. While you wait, the reader is "Consulting the oracle..." or "Arguing with the bookstore owner...".
- **Smarter title sort:** "The Secret Garden" goes under S, not T. You can turn this off in Settings.
- **Less waiting:** lists load from memory, and covers fill in after the page appears.

Everything else works as it does in CrossPoint. See its [User Guide](./USER_GUIDE.md).

## Before you try it

- I have tested it only on my own X4 Pro.
- There are no downloads and no promise of support. For those, use [CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader).
- Titles that start with the same 12 characters can appear out of order.

To build it, install [pioarduino PlatformIO Core](https://github.com/pioarduino/platformio-core), then run:

```bash
git clone --recursive https://github.com/andrea-antal/crosspoint-touch.git
cd crosspoint-touch
pio run -e x4pro
```

## Credit and licence

CrossPoint Reader is the work of its [contributors](https://github.com/crosspoint-reader/crosspoint-reader/graphs/contributors). This fork is not an official CrossPoint project, and it is not affiliated with Xteink.

The code keeps CrossPoint's [MIT licence](./LICENSE). Third-party parts and the built firmware have [their own terms](./licenses/README.md).
