"""Spark .material files and their textures as SCCT textures and Shaders.

A .material file is a short text file of key = "value" lines: the shader and
its maps (albedoMap, normalMap, specularMap, emissiveMap, opacityMap), as
paths relative to the game's ns2 folder (or a mod's output folder). The
earliest builds wrote XML instead (<map type="texture" value="..."/>), which
is read into the same keys. Only the
colour, opacity and emissive maps have an SCCT counterpart; normal and
specular maps are listed in the report and not used.

Reading DDS needs Pillow. Without it, or when a file is missing, the material
gets the mauve checker the R6V converter uses and a line in
material-exceptions.json; nothing is substituted quietly.
"""
import re
import struct
from pathlib import Path

try:
    from PIL import Image
except ImportError:  # pragma: no cover - exercised only where Pillow is absent
    Image = None

ALPHA_SHADER_HINTS = ('alpha', 'decal', 'glass', 'translucent', 'transparent', 'foliage', 'grate', 'fence')
TRANSLUCENT_HINTS = ('glass', 'translucent', 'transparent')


XML_MAPS = {'texture': 'albedoMap', 'diffuse': 'albedoMap', 'bump': 'normalMap', 'normal': 'normalMap', 'specular': 'specularMap',
            'emissive': 'emissiveMap', 'opacity': 'opacityMap'}


def parse_material(text):
    """key -> value for the quoted and bare assignments in a .material file."""
    found = {}
    if text.lstrip().startswith('<'):
        for kind, value in re.findall(r'<map\s+type="([^"]*)"\s+value="([^"]*)"', text):
            if kind.lower() in XML_MAPS:
                found.setdefault(XML_MAPS[kind.lower()], value)
        return found
    for key, quoted, bare in re.findall(r'^\s*([A-Za-z_]\w*)\s*=\s*(?:"([^"]*)"|([^\s,{}"]+))', text, re.M):
        found.setdefault(key, quoted if quoted else bare)
    return found


def resolve(relative, roots):
    """The first root that holds relative, ignoring case (Spark paths are Windows paths)."""
    parts = [p for p in relative.replace('\\', '/').split('/') if p not in ('', '.')]
    for root in roots:
        at = Path(root)
        for part in parts:
            exact = at / part
            if exact.exists():
                at = exact
                continue
            match = None
            if at.is_dir():
                match = next((child for child in at.iterdir() if child.name.lower() == part.lower()), None)
            if match is None:
                at = None
                break
            at = match
        if at is not None and at.is_file():
            return at
    return None


def write_bmp(path, width, height, pixel):
    """A 24-bit BMP from pixel(x, y) -> (r, g, b), without Pillow."""
    row = (width * 3 + 3) & ~3
    data = bytearray()
    for y in range(height - 1, -1, -1):
        line = bytearray()
        for x in range(width):
            r, g, b = pixel(x, y)
            line += bytes((b, g, r))
        data += line + b'\0' * (row - len(line))
    header = b'BM' + struct.pack('<IHHI', 54 + len(data), 0, 0, 54) + struct.pack('<IiiHHIIiiII', 40, width, height, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    Path(path).write_bytes(header + data)


def checker(path):
    write_bmp(path, 32, 32, lambda x, y: (160, 80, 145) if (x < 16) == (y < 16) else (120, 110, 120))


def _power_of_two(image, limit):
    """Resize to the nearest power of two on each side, at most limit."""
    def fit(n):
        p = 1
        while p * 2 <= n:
            p *= 2
        if n - p > p * 2 - n:
            p *= 2
        return max(1, min(p, limit))
    size = (fit(image.width), fit(image.height))
    return image if size == image.size else image.resize(size, Image.Resampling.LANCZOS)


def convert(materials, roots, out, package, options):
    """Prepare one SCCT Shader per level material.

    materials: the level's .material paths, by index. Returns (results by
    index, texture imports, shader definitions, texture edits) in the shapes
    the native import job takes."""
    out.mkdir(parents=True, exist_ok=True)
    limit = options.get('maxTexture', 1024)
    results, imports, shaders, edits = {}, [], [], []

    def imported(image, name, alpha):
        file = out / (name + ('.tga' if alpha else '.bmp'))
        image.convert('RGBA' if alpha else 'RGB').save(file)
        imports.append({'name': name, 'file': str(file), 'alpha': alpha, 'width': image.width, 'height': image.height})
        if alpha:
            edits.append({'object': package + '.' + name, 'properties': {'bAlphaTexture': 'True'}})
        return "Texture'" + package + '.' + name + "'"

    def load(relative, notes, what):
        if not relative:
            return None
        file = resolve(relative, roots)
        if file is None:
            notes.append(f'{what} not found under the given roots: {relative}')
            return None
        if Image is None:
            notes.append(f'Pillow is not installed, so {what} could not be decoded: {relative}')
            return None
        try:
            return _power_of_two(Image.open(file).convert('RGBA'), limit)
        except Exception as error:  # an unsupported DDS variant is reported, not fatal
            notes.append(f'{what} could not be decoded ({error}): {relative}')
            return None

    for index, source in enumerate(materials):
        native, texture = f'SPM{index:04d}', f'SPT{index:04d}'
        notes, fields = [], {}
        file = resolve(source, roots) if roots else None
        if file is None:
            notes.append('Material file not found under the given roots.' if roots else 'No NS2 folder was given, so no material was read.')
        else:
            fields = parse_material(file.read_text(encoding='utf-8', errors='replace'))
        shader = fields.get('shader', '').lower()
        hint = shader + ' ' + source.lower()
        colour = load(fields.get('albedoMap'), notes, 'Colour map') if fields else None
        props = {'TwoSided': 'False'}
        if colour is None:
            name = out / (texture + '.bmp')
            checker(name)
            imports.append({'name': texture, 'file': str(name), 'alpha': False, 'width': 32, 'height': 32})
            diffuse = "Texture'" + package + '.' + texture + "'"
            quality = 'missing colour'
            notes.append('Visible mauve checker marks the unresolved colour; no substitute claimed.')
        else:
            quality = 'source texture'
            mask = load(fields.get('opacityMap'), notes, 'Opacity map')
            if mask is not None:
                alpha = mask.getchannel('A') if mask.getextrema()[3][0] < 255 else mask.convert('L')
                colour.putalpha(alpha.resize(colour.size, Image.Resampling.BILINEAR))
                notes.append('Opacity map combined into the colour alpha.')
            cut = any(word in hint for word in ALPHA_SHADER_HINTS) or mask is not None
            has_alpha = cut and colour.getextrema()[3][0] < 255
            diffuse = imported(colour, texture, has_alpha)
            if has_alpha:
                props['OutputBlending'] = 'OB_Translucent' if any(word in hint for word in TRANSLUCENT_HINTS) else 'OB_Masked'
                props['Opacity'] = diffuse
                props['TwoSided'] = 'True'
                notes.append('Blend chosen from the shader name; the Spark shader itself is not reproduced.')
            emissive = load(fields.get('emissiveMap'), notes, 'Emissive map')
            if emissive is not None:
                props['SelfIllumination'] = imported(emissive, f'SPE{index:04d}', False)
                notes.append('Static emissive input; animation and bloom are not reconstructed.')
            elif 'skybox' in hint:
                props['SelfIllumination'] = diffuse
                notes.append('Sky material: lit by itself. An SCCT sky is normally a Fake Backdrop surface; review.')
        props['Diffuse'] = diffuse
        for key in ('normalMap', 'specularMap'):
            if fields.get(key):
                notes.append(f'{key} is not used: {fields[key]}')
        shaders.append({'class': 'Engine.Shader', 'package': package, 'name': native, 'properties': props})
        results[index] = {'source': source, 'native': package + '.' + native, 'name': native, 'shader': fields.get('shader', ''),
                          'quality': quality, 'notes': notes, 'properties': props}
    return results, imports, shaders, edits
