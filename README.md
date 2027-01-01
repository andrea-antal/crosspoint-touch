# Crosspoint Touch

**A faster, easier Library for the Xteink X4 Pro.** This is my personal fork of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) 2.1.0, the open-source e-reader firmware. I wanted to find a book with one tap, without long presses or tiny letters.

| Jump to a section | Browse by cover | Get a surprise |
|:---:|:---:|:---:|
| <img src="docs/images/touch/title-page-buttons.png" width="240" alt="Title list with five large letter buttons, A-G to U-Z, down the right side"> | <img src="docs/images/touch/recent-covers.png" width="240" alt="Recent tab with four book covers in a grid"> | <img src="docs/images/touch/surprise-me.png" width="240" alt="Surprise Me screen with one large cover and the buttons Open and Another"> |

## What is different

- **Page buttons:** up to six large buttons jump through the Title and Author lists.
- **Cover grid:** Recent shows four covers at a time. Swipe for more. A book without a cover gets one made from its title.
- **Surprise Me:** tap the dice for a random book. While you wait, the reader is "Consulting the oracle..." or "Arguing with the bookstore owner...".
- **Smarter title sort:** "The Time Machine" goes under T for Time. You can turn this off in Settings.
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
