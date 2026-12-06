"""Embed the offline browser assets in base firmware; no filesystem upload needed."""
from pathlib import Path

if '__file__' in globals():
    root = Path(__file__).resolve().parents[1]
else:
    Import('env')
    root = Path(env.subst('$PROJECT_DIR'))
output = '#pragma once\n#include <Arduino.h>\n'
for name, filename in [('kSurveyHtml', 'survey.html'), ('kSurveyJs', 'survey.js'), ('kRinexJs', 'rinex.js'),
                       ('kBasePositionHtml', 'base-position.html'), ('kBasePositionJs', 'base-position.js'),
                       ('kSdHtml', 'sd.html'), ('kWiringText', 'wiring.txt')]:
    content = (root / 'web' / filename).read_text(encoding='utf-8')
    assert ')SURVEY"' not in content
    output += f'const char {name}[] PROGMEM = R"SURVEY({content})SURVEY";\n'
target = root / 'src' / 'base' / 'SurveyAssets.h'
if not target.exists() or target.read_text(encoding='utf-8') != output:
    target.write_text(output, encoding='utf-8')
