"""The pictures of the TC counter (runtime/src/overlay/tc_counter.h) as one sheet, and that sheet in the program.

  python tools/hud/tc_counter_art.py sheet FOLDER OUT.png [MARK.png]
                                                            puts digit-0.png to digit-9.png, wave.png or swirl.png and
                                                            ring.png of FOLDER together, and the small sign for the
                                                            mark of a chase: MARK.png in small (the pictures of
                                                            overlay/chase_mark.h), else drawn here; needs Pillow
  python -I tools/hud/tc_counter_art.py embed               writes assets/tc-counter/tc-counter.png as bytes into
                                                            runtime/src/overlay/tc_counter_art.inc

assets/tc-counter holds an original drawing for this project (see its README). A guest fighter's folder may have a sheet
of its own, which stays on the player's PC.
"""
import pathlib
import sys

SCALE = 6  # pixels for one point, the unit of tc_counter.h
SHEET = (64, 204)
RING = (0, 0, 64, 64)
SWIRL = (2, 65, 60, 38)
DIGIT = (20, 24)
SIGN = (32, 179, 24, 24)


def digit_place(digit):
    return 1 + digit % 3 * 21, 104 + digit // 3 * 25


def small_mark(mark):
    """The two rings and the three points of the mark, without its bubble, as large as they are visible."""
    from PIL import Image
    pictures = Image.open(mark).convert('RGBA')
    side = pictures.size[0] // 2
    whole = Image.new('RGBA', (side, side))
    for number in (1, 0, 2):
        left, top = number % 2 * side, number // 2 * side
        whole = Image.alpha_composite(whole, pictures.crop((left, top, left + side, top + side)))
    edge = side * 41 // 512
    whole = whole.crop((edge, edge, side - edge, side - edge))
    small = whole.resize((SIGN[2] * SCALE, SIGN[3] * SCALE), Image.LANCZOS)
    # The lines get thin when they are so small: stronger, so that they stay visible.
    small.putalpha(small.getchannel('A').point(lambda alpha: min(255, round(alpha * 1.7))))
    return small


def drawn_mark():
    """Two circles and three points, for everybody who has no pictures of the mark."""
    import math

    from PIL import Image, ImageDraw, ImageFilter
    fine = 4  # drawn larger and made smaller again, for smooth edges
    side = SIGN[2] * SCALE * fine
    middle = side / 2

    def shape(wider):
        layer = Image.new('L', (side, side))
        draw = ImageDraw.Draw(layer)
        for radius, line in ((0.33, 0.035), (0.19, 0.022)):
            outer = side * (radius + line / 2) + wider
            draw.ellipse((middle - outer, middle - outer, middle + outer, middle + outer), outline=255,
                         width=round(side * line + 2 * wider))
        for turn in (-90, 30, 150):
            def spot(along, aside):
                angle = math.radians(turn)
                return (middle + side * (along * math.cos(angle) - aside * math.sin(angle)),
                        middle + side * (along * math.sin(angle) + aside * math.cos(angle)))
            kite = [spot(0.12, 0), spot(0.25, 0.055), spot(0.49, 0), spot(0.25, -0.055)]
            draw.polygon(kite, fill=255)
            if wider:
                draw.line(kite + kite[:2], fill=255, width=round(2 * wider), joint='curve')
        return layer

    glow = shape(side * 0.012).filter(ImageFilter.GaussianBlur(side * 0.012))
    result = Image.composite(Image.new('RGBA', (side, side), (96, 232, 255, 255)),
                             Image.merge('RGBA', [Image.new('L', (side, side), c) for c in (24, 72, 255)] + [glow]),
                             shape(0))
    return result.resize((SIGN[2] * SCALE, SIGN[3] * SCALE), Image.LANCZOS)


def sheet(folder, out, mark=None):
    from PIL import Image, ImageChops, ImageFilter
    folder = pathlib.Path(folder)
    of_the_game = (folder / 'swirl.png').exists()

    def scaled(picture, size):
        """With the colours weighed by the opacity, or the edges take on the colour of what cannot be seen."""
        size = (size[0] * SCALE, size[1] * SCALE)
        grows = size[0] > picture.size[0]
        red, green, blue, alpha = picture.split()
        parts = [ImageChops.multiply(c, alpha).resize(size, Image.BICUBIC if grows else Image.LANCZOS)
                 for c in (red, green, blue)] + [alpha.resize(size, Image.BICUBIC if grows else Image.LANCZOS)]
        if grows:  # small pictures have steps at their edges: soften those, then make the edge narrow again
            soft = ImageFilter.GaussianBlur(size[0] / picture.size[0] * 0.42)
            parts = [part.filter(soft) for part in parts]
        out = []
        for red, green, blue, alpha in zip(*(part.getdata() for part in parts)):
            opacity = min(255, max(0, round((alpha - 128) * 2.2 + 128))) if grows else alpha
            out.append(tuple(min(255, c * 255 // alpha) for c in (red, green, blue)) + (opacity,) if alpha else (0,) * 4)
        result = Image.new('RGBA', size)
        result.putdata(out)
        return result

    def ring():
        """Light: how bright it is says how strong it is, whatever the picture has behind it."""
        picture = Image.open(folder / 'ring.png').convert('RGBA')
        light = ImageChops.multiply(picture.convert('RGB').convert('L'), picture.getchannel('A'))
        if of_the_game:  # a small one, made larger without smoothing
            light = light.filter(ImageFilter.GaussianBlur(light.size[0] / 90))
        size = (RING[2] * SCALE, RING[3] * SCALE)
        white = Image.new('L', size, 255)
        return Image.merge('RGBA', [white, white, white, light.resize(size, Image.BICUBIC)])

    def piece(name, size):
        return scaled(Image.open(folder / name).convert('RGBA'), size)

    result = Image.new('RGBA', (SHEET[0] * SCALE, SHEET[1] * SCALE))
    result.paste(ring(), (RING[0] * SCALE, RING[1] * SCALE))
    result.paste(piece('swirl.png' if of_the_game else 'wave.png', SWIRL[2:]), (SWIRL[0] * SCALE, SWIRL[1] * SCALE))
    for digit in range(10):
        x, y = digit_place(digit)
        result.paste(piece(f'digit-{digit}.png', DIGIT), (x * SCALE, y * SCALE))
    result.paste(small_mark(mark) if mark else drawn_mark(), (SIGN[0] * SCALE, SIGN[1] * SCALE))
    result.save(out, optimize=True)
    print(f'{out}: {result.size[0]} x {result.size[1]}, {pathlib.Path(out).stat().st_size} bytes')


def embed(source='assets/tc-counter/tc-counter.png', out='runtime/src/overlay/tc_counter_art.inc'):
    data = pathlib.Path(source).read_bytes()
    lines = ['// The pictures of the TC counter (assets/tc-counter), as a PNG file. Generated by',
             '// tools/hud/tc_counter_art.py; do not edit by hand.', '// clang-format off',
             'inline constexpr unsigned char kTcCounterPng[] = {']
    lines += ['    ' + ', '.join(f'0x{b:02x}' for b in data[i:i + 24]) + ',' for i in range(0, len(data), 24)]
    lines += ['};', '// clang-format on']
    pathlib.Path(out).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    print(f'{len(data)} bytes -> {out}')


if __name__ == '__main__':
    if sys.argv[1:2] == ['sheet'] and len(sys.argv) in (4, 5):
        sheet(*sys.argv[2:])
    elif sys.argv[1:] == ['embed']:
        embed()
    else:
        sys.exit(__doc__)
