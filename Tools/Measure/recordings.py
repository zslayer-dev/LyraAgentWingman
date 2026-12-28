"""측정 결과와 게임 녹화를 오간다.

python recordings.py export results.json <출력 폴더>
    bench.py 결과를 게임 녹화 파일로 바꾼다. AgentWingman.Provider Mock으로 재생한다.
    문장마다 첫 정답을 고르고, 정답이 없으면 그 문장은 만들지 않는다. 그래서 녹화는 정확도를 보여 주는 자료가 아니다.
python recordings.py grade <녹화 폴더 또는 파일>...
    게임이 남긴 녹화를 bench.py와 같은 기준으로 채점한다. 지시문이나 도구 정의가 requests.json과 다른 녹화는 건너뛴다.
"""
import collections
import glob
import hashlib
import json
import os
import re
import statistics
import sys

import bench


def scenario_id(command):
    """게임의 MakeScenarioId와 같다: 공백 정리, 소문자, UTF-8 SHA1 앞 12자리."""
    return 'cmd_' + hashlib.sha1(' '.join(command.split()).lower().encode('utf-8')).hexdigest()[:12]


def export(results_path, out_dir):
    data = bench.load_requests()
    with open(results_path, encoding='utf-8') as f:
        results = json.load(f)
    if (results['promptHash'], results['schemaHash']) != (data['promptHash'], data['schemaHash']):
        sys.exit('지시문이나 도구 정의가 requests.json과 다른 결과')
    os.makedirs(out_dir, exist_ok=True)
    for command in data['commands']:
        text = command['command']
        answer = next((a for a in results['answers'] if a['command'] == text and a['status'] == 200
                       and bench.grade(a['body'], command['accepted'])['correct']), None)
        if not answer:
            print('정답 없음, 건너뜀:', text)
            continue
        plan = bench.parse_plan(answer['body'])[1]
        recording = {
            'format': 1, 'scenarioId': scenario_id(text), 'commandText': text, 'normalizedCommand': ' '.join(text.split()).lower(),
            'recordedAtUtc': results['measuredAtUtc'], 'profile': results['profile'], 'model': results['model'],
            'reasoningEffort': results['extra'].get('reasoning_effort', ''), 'wireFormat': 'ChatCompletions',
            'schemaHash': data['schemaHash'], 'promptHash': data['promptHash'], 'contextHash': data['contextHash'],
            'httpStatus': answer['status'], 'elapsedSeconds': round(answer['seconds'], 3),
            'expect': {'kind': 'Plan', 'steps': len(plan['steps']), 'actions': [s['action'] for s in plan['steps']], 'reply': plan.get('reply') or ''},
            'requestBody': answer['requestBody'], 'responseBody': answer['body']}
        path = os.path.join(out_dir, recording['scenarioId'] + '.json')
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(recording, f, ensure_ascii=False, indent='\t')
        print('%s round %d %s' % (os.path.basename(path), answer['round'], text))


def accepted_for(recording, command):
    """게임 안에서 새로 잰 녹화는 거리가 달라 '제일 가까운 거점'의 답이 바뀔 수 있다. 그 요청의 거리로 다시 정한다."""
    if '가까운' not in command['command']:
        return command['accepted']
    user = json.loads(recording['requestBody'])['messages'][1]['content']
    points = re.findall(r'"id":"(CP_\d+)","kind":"ControlPoint","distanceM":([\d.]+)', user)
    if not points:
        return command['accepted']
    nearest = min(points, key=lambda p: float(p[1]))[0]
    return [[{'action': 'MoveToTarget', 'targetId': nearest}]]


def grade(paths):
    data = bench.load_requests()
    commands = {scenario_id(c['command']): c for c in data['commands']}
    files = [f for p in paths for f in (sorted(glob.glob(os.path.join(p, '*.json'))) if os.path.isdir(p) else [p])]
    groups, skipped = collections.defaultdict(list), 0
    for path in files:
        with open(path, encoding='utf-8') as f:
            r = json.load(f)
        if (r.get('promptHash'), r.get('schemaHash')) != (data['promptHash'], data['schemaHash']) or r['scenarioId'] not in commands:
            skipped += 1
            continue
        result = bench.grade(r['responseBody'], accepted_for(r, commands[r['scenarioId']]))
        groups[(r['profile'], r['model'])].append({'grade': result, 'status': r['httpStatus'], 'seconds': r['elapsedSeconds'], 'body': r['responseBody']})
        if not result['correct'] or result['unspokenHold']:
            print('%s %s | %s | %s' % ('X' if not result['correct'] else '시간을 붙임', r['profile'], r['commandText'], result['detail']))
    for key, rows in groups.items():
        usage = [json.loads(r['body']).get('usage', {}) for r in rows if r['status'] == 200]
        tokens = {k: round(statistics.mean(u.get(k, 0) for u in usage)) for k in ('prompt_tokens', 'completion_tokens')} if usage else {}
        print(key, json.dumps(bench.summarize(rows)), tokens)
    print('건너뜀 %d개(지시문·도구 정의가 다르거나 requests.json에 없는 문장)' % skipped)


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == 'export':
        export(sys.argv[2], sys.argv[3])
    elif len(sys.argv) >= 3 and sys.argv[1] == 'grade':
        grade(sys.argv[2:])
    else:
        sys.exit(__doc__)
