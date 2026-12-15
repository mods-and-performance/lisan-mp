"""Apply inspected prop labels to the build catalogue. Run from the repository root."""
import argparse
import csv
import json
import math
import re
from collections import Counter
from pathlib import Path

CATALOGUE = Path(__file__).resolve().parents[1] / "server/builtin/lisan-build/data/furniture.json"
PRICES = dict(seating=125, tables=150, beds=350, storage=220, lighting=80, decor=60,
              electronics=400, kitchen=250, bathroom=180, plants=45, gym=300, outdoor=100)


def slug(value):
    return re.sub('[^a-z0-9]+', '_', value.casefold()).strip('_')


def records(path, fields):
    with path.open(encoding='utf-8-sig', newline='') as f:
        reader = csv.DictReader(f, strict=True)
        if not set(fields) <= set(reader.fieldnames or []):
            raise ValueError(f'{path} missing required columns {fields}')
        for row in reader:
            if None in row or None in row.values():
                raise ValueError(f'{path} incomplete row {reader.line_num}')
            key = row['model'].strip().upper().removeprefix('0X')
            if not re.fullmatch('[A-F0-9]{16}', key) or not int(key, 16):
                raise ValueError(f'{path} invalid key on row {reader.line_num}')
            yield key, row


def size(row):
    values = [float(row.get(k) or 0) for k in ('width', 'depth', 'height')]
    if all(math.isfinite(x) and 0 < x < 1000 for x in values):
        return values


def merge(folder, catalogue=CATALOGUE, dry_run=False):
    counts, sizes = Counter(), {}
    harvest = folder / 'props-harvest.csv'
    if harvest.exists():
        for key, row in records(harvest, ['model', 'count']):
            n = int(row['count'])
            if n <= 0:
                raise ValueError('Expected positive sighting count')
            counts[key] += n
            if dims := size(row):
                sizes[key] = dims
    # A successful direct /props try may have no pool sighting. Last label wins.
    labels = dict(records(folder / 'props-labels.csv', ['model', 'category', 'name', 'use']))
    items = json.loads(catalogue.read_text(encoding='utf-8'))
    aliases = {}
    for item in items:
        for value in (item['id'], item['label'], item['model']):
            aliases[slug(value)] = item
    added = updated = 0
    claimed = set()
    for key, row in labels.items():
        name, category = row['name'].strip(), row['category'].strip().lower()
        ident = slug(name)
        if not ident or category not in PRICES:
            raise ValueError(f'Invalid name or category for {key}')
        item = aliases.get(ident)
        if item is None:
            item = dict(id=ident, label=name, category=category, price=PRICES[category], use='none')
            items.append(item)
            aliases[ident] = item
            added += 1
        elif item.get('verified') and item['model'].upper() != key:
            raise ValueError(f'Conflicting models for {name}')
        elif not item.get('verified'):
            updated += 1
        if item['id'] in claimed:
            raise ValueError(f'Duplicate destination {name}')
        claimed.add(item['id'])
        item.update(model=key, verified=True, use=row['use'].strip() or item['use'])
        if dims := size(row) or sizes.get(key):
            item['size'] = dims
    if labels and not dry_run:
        tmp = catalogue.with_suffix('.json.tmp')
        tmp.write_text('[\n' + ',\n'.join('  ' + json.dumps(x, ensure_ascii=False) for x in items)
                       + '\n]\n', encoding='utf-8')
        tmp.replace(catalogue)
    return dict(sightings=sum(counts.values()), models=len(counts), labels=len(labels),
                unlocked=updated, added=added, verified=sum(x['verified'] for x in items), total=len(items))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path, help='Directory containing the plugin CSV files')
    parser.add_argument('--catalogue', type=Path, default=CATALOGUE)
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()
    try:
        print(merge(args.folder, args.catalogue, args.dry_run))
    except (ValueError, OSError, csv.Error) as error:
        parser.error(str(error))
