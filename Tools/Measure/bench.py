"""AgentWingman이 만든 요청을 OpenAI 호환 서버(Ollama, vLLM)에 보내 응답 시간, 정확도, 동시 처리량을 잰다.

사용: python bench.py --base-url http://127.0.0.1:8000/v1 --model Qwen/Qwen3.5-4B --profile vLLM --out results.json
- 표준 라이브러리만 쓴다. 비용이 드는 서버로 잘못 보내지 않도록 이 PC(localhost) 주소만 받는다.
- 요청과 정답은 requests.json에 있다. 지시문과 도구 정의는 게임이 만든 것 그대로이고, 정답은 재기 전에 고정했다.
- 게임이 보내지 않는 값(temperature, max_tokens)은 여기서도 보내지 않는다. 서버와 모델의 기본값이 쓰인다.
- 시간 초과, HTTP 오류, 도구를 부르지 않은 답, 형식이 깨진 답은 모두 오답으로 센다.
"""
import argparse
import concurrent.futures
import json
import math
import os
import random
import re
import statistics
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

MAX_ID_LENGTH = 64  # 게임의 AIAgentPlanSchema.h와 같다
LOCAL_HOSTS = ('localhost', '127.0.0.1', '::1')
STEP_KEYS = {'action': str, 'targetId': str, 'abilityId': str, 'durationSeconds': (int, float)}
# 행동: (targetId 필수, abilityId 필수, durationSeconds 허용). 게임의 AIAgentPlanSchema.cpp와 같다.
ACTIONS = {'MoveToTarget': (True, False, False), 'CastAbility': (False, True, False),
           'HoldPosition': (False, False, True), 'FollowTarget': (True, False, False)}


def load_requests(path=None):
    path = path or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'requests.json')
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def read_content(message):
    """content가 문자열이면 그대로, 조각 배열이면 text를 이어 붙인다(게임과 같음)."""
    content = message.get('content')
    if isinstance(content, list):
        return ''.join(p['text'] for p in content if isinstance(p, dict) and isinstance(p.get('text'), str))
    return content if isinstance(content, str) else ''


def parse_plan(body):
    """응답 본문 -> (종류, 계획 또는 이유). 게임의 AIAgentPlanParser.cpp와 같은 규칙을 옮겨 적었다."""
    try:
        message = json.loads(body)['choices'][0]['message']
        calls = message.get('tool_calls')
    except (ValueError, KeyError, IndexError, TypeError, AttributeError):
        return 'ParseFailed', 'ResponseMalformed'
    if not calls:
        content = read_content(message)
        return ('TextOnly', content) if content.strip() else ('ParseFailed', 'EmptyResponse')
    if len(calls) > 1:
        return 'ParseFailed', 'MultipleToolCalls:%d' % len(calls)
    try:
        function = calls[0]['function']
        if function['name'] != 'submit_plan':
            return 'ParseFailed', 'UnknownTool:%s' % function['name']
        args = function['arguments']
        args = json.loads(args) if isinstance(args, str) else args
    except (ValueError, KeyError, TypeError):
        return 'ParseFailed', 'ArgumentsNotJson'
    if not isinstance(args, dict):
        return 'ParseFailed', 'ArgumentsNotJson'
    reason = check_plan(args)
    return ('ParseFailed', reason) if reason else ('Plan', args)


def check_plan(args):
    if set(args) - {'reply', 'steps'}:
        return 'UnknownKey'
    reply, steps = args.get('reply'), args.get('steps')
    if reply is not None and (not isinstance(reply, str) or len(reply) > 200):
        return 'BadReply'
    if not isinstance(steps, list):
        return 'BadSteps'
    if len(steps) > 5:
        return 'TooManySteps:%d' % len(steps)
    if not steps and not (reply or '').strip():
        return 'EmptyPlan'
    for i, step in enumerate(steps):
        if not isinstance(step, dict):
            return 'WrongType:steps[%d]' % i
        for key, value in step.items():
            if key not in STEP_KEYS:
                return 'UnknownKey:steps[%d].%s' % (i, key)
            if value is not None and (isinstance(value, bool) or not isinstance(value, STEP_KEYS[key])):
                return 'WrongType:steps[%d].%s' % (i, key)
        if step.get('action') not in ACTIONS:
            return 'UnknownAction:%s' % step.get('action')
        target, ability, duration = ACTIONS[step['action']]
        has_target, has_ability = (bool((step.get(k) or '').strip()) for k in ('targetId', 'abilityId'))
        if (target and not has_target) or (ability and not has_ability):
            return 'MissingField:steps[%d]' % i
        if (not ability and has_ability) or (not duration and step.get('durationSeconds') is not None):
            return 'FieldNotAllowed:steps[%d]' % i
        if duration and step.get('durationSeconds') is not None and not 0 < step['durationSeconds'] <= 60:
            return 'DurationOutOfRange:steps[%d]' % i
        if any(len(step.get(k) or '') > MAX_ID_LENGTH for k in ('targetId', 'abilityId')):
            return 'StringTooLong:steps[%d]' % i
    return None


def canonical(steps):
    """비교용 모양. 대상이 있는 HoldPosition은 '그곳으로 이동 + 지키기'와 같다(게임도 그렇게 실행한다)."""
    out = []
    for step in steps:
        target = step.get('targetId') or ''
        if step['action'] == 'HoldPosition':
            if target and (not out or out[-1][:2] != ('MoveToTarget', target)):
                out.append(('MoveToTarget', target, '', None))
            out.append(('HoldPosition', '', '', step.get('durationSeconds')))
        else:
            out.append((step['action'], target, step.get('abilityId') or '', None))
    return out


def grade(body, accepted):
    """-> dict(correct, unspokenHold, kind, detail). 마지막 지키기에 말하지 않은 시간을 붙인 것은 정답으로 세고 따로 표시한다."""
    kind, value = parse_plan(body)
    if kind != 'Plan':
        return {'correct': False, 'unspokenHold': False, 'kind': kind, 'detail': str(value)[:200]}
    got = canonical(value['steps'])
    detail = ' -> '.join('%s(%s)' % (s[0], ','.join(str(v) for v in s[1:] if v not in ('', None))) for s in got)
    for steps in accepted:
        want = canonical(steps)
        if got == want:
            return {'correct': True, 'unspokenHold': False, 'kind': kind, 'detail': detail}
        # 게임은 명령에 시간이 없으면 마지막 HoldPosition의 시간을 뺀다(Plan adjusted).
        if want and want[-1] == ('HoldPosition', '', '', None) and got and got[-1][0] == 'HoldPosition' and got[:-1] == want[:-1]:
            return {'correct': True, 'unspokenHold': True, 'kind': kind, 'detail': detail}
    return {'correct': False, 'unspokenHold': False, 'kind': kind, 'detail': detail}


def build_body(data, command, model, extra, user=None):
    # 키 순서도 게임과 같게 둔다.
    body = {'model': model,
            'messages': [{'role': 'system', 'content': data['systemPrompt']}, {'role': 'user', 'content': user or command['user']}],
            'tools': data['tools'], 'stream': False}
    body.update(extra)
    return json.dumps(body, ensure_ascii=False, separators=(',', ':'))


def send(base_url, body, timeout):
    """-> dict(status, seconds, body, error)"""
    request = urllib.request.Request(base_url.rstrip('/') + '/chat/completions', data=body.encode('utf-8'),
                                     headers={'Content-Type': 'application/json'})
    start = time.perf_counter()
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            text, status, error = response.read().decode('utf-8'), response.status, ''
    except urllib.error.HTTPError as e:
        text, status, error = e.read().decode('utf-8', 'replace'), e.code, 'HttpStatus'
    except OSError as e:
        reason = getattr(e, 'reason', e)
        text, status = '', 0
        error = 'TimedOut' if isinstance(reason, TimeoutError) else 'ConnectionError'
    return {'status': status, 'seconds': time.perf_counter() - start, 'body': text, 'error': error}


def output_tokens(result):
    try:
        return json.loads(result['body'])['usage']['completion_tokens']
    except (ValueError, KeyError, TypeError):
        return 0


def percentile(values, q):
    """가장 가까운 순위 방식"""
    ordered = sorted(values)
    return ordered[max(0, math.ceil(q * len(ordered)) - 1)]


def summarize(rows):
    ok = [r['seconds'] for r in rows if r['status'] == 200]
    return {'count': len(rows), 'correct': sum(r['grade']['correct'] for r in rows),
            'unspokenHold': sum(r['grade']['unspokenHold'] for r in rows), 'answered': len(ok),
            'medianSeconds': round(statistics.median(ok), 3) if ok else None,
            'minSeconds': round(min(ok), 3) if ok else None, 'maxSeconds': round(max(ok), 3) if ok else None}


def run_accuracy(args, data, extra):
    """정답률과 하나씩 보낼 때의 응답 시간. 같은 문장이 연달아 가지 않게 돌아가며 보낸다."""
    rows, failures = [], 0
    rounds = max(c['count'] for c in data['commands'])
    for round_index in range(1, rounds + 1):
        for command in data['commands']:
            if round_index > command['count']:
                continue
            body = build_body(data, command, args.model, extra)
            result = send(args.base_url, body, args.timeout)
            result.update(command=command['command'], round=round_index, requestBody=body, grade=grade(result['body'], command['accepted']))
            rows.append(result)
            print('%-6.2fs %s %s | %s' % (result['seconds'], 'O' if result['grade']['correct'] else 'X', command['command'],
                                         result['error'] or result['grade']['detail']), flush=True)
            failures = failures + 1 if result['status'] != 200 else 0
            if failures >= 3:
                sys.exit('응답 실패가 3번 이어져 멈춤: %s %s' % (result['error'], result['body'][:300]))
    return rows


def vary_distances(text, rng):
    """거리 값만 조금 바꾼다. 똑같은 요청이 되풀이돼 캐시로 빨라지는 것을 막는다(지시문은 게임처럼 같다)."""
    return re.sub(r'("distanceM":)(\d+\.\d)', lambda m: m.group(1) + ('%.1f' % (float(m.group(2)) + rng.uniform(0.1, 3.0)) if m.group(2) != '0.0' else '0.0'), text)


def run_load(args, data, extra):
    rng = random.Random(39)
    levels = []
    for concurrency in args.concurrency:
        commands = data['commands']
        bodies = [build_body(data, commands[i % len(commands)], args.model, extra, vary_distances(commands[i % len(commands)]['user'], rng))
                  for i in range(args.load_requests)]
        start = time.perf_counter()
        with concurrent.futures.ThreadPoolExecutor(concurrency) as pool:
            results = list(pool.map(lambda b: send(args.base_url, b, args.timeout), bodies))
        wall = time.perf_counter() - start
        ok = [r for r in results if r['status'] == 200]
        level = {'concurrency': concurrency, 'requests': len(results), 'failed': len(results) - len(ok), 'wallSeconds': round(wall, 2),
                 'requestsPerSecond': round(len(ok) / wall, 3), 'outputTokensPerSecond': round(sum(map(output_tokens, ok)) / wall, 1),
                 'medianSeconds': round(statistics.median(r['seconds'] for r in ok), 3) if ok else None,
                 'p95Seconds': round(percentile([r['seconds'] for r in ok], 0.95), 3) if ok else None}
        levels.append(level)
        print(level, flush=True)
        if len(ok) < len(results) / 2:
            print('절반 넘게 실패해 더 높은 동시 요청은 재지 않음')
            break
    return levels


def prefix_cache(base_url):
    """vLLM의 프리픽스 캐시 누적 값. 다른 서버면 빈 dict."""
    try:
        url = urllib.parse.urlsplit(base_url)
        with urllib.request.urlopen('%s://%s/metrics' % (url.scheme, url.netloc), timeout=10) as response:
            text = response.read().decode('utf-8', 'replace')
    except OSError:
        return {}
    return {m.group(1): float(m.group(2)) for m in re.finditer(r'^vllm:(prefix_cache_(?:queries|hits)_total)\{[^}]*\} (\S+)', text, re.M)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--base-url', required=True)
    parser.add_argument('--model', required=True)
    parser.add_argument('--profile', required=True, help='결과에 적을 이름(vLLM, Ollama)')
    parser.add_argument('--extra', default='{}', help='본문에 더할 JSON. 게임 프로필이 보내는 값만 넣는다')
    parser.add_argument('--env', help='장비와 버전을 적은 JSON 파일')
    parser.add_argument('--requests', help='requests.json 위치')
    parser.add_argument('--timeout', type=float, default=120.0)
    parser.add_argument('--concurrency', type=int, nargs='*', default=[1, 4, 8, 16])
    parser.add_argument('--load-requests', type=int, default=48)
    parser.add_argument('--smoke', action='store_true', help='문장 3개만 보내 도구 호출이 하나라도 나오는지 본다(없으면 종료 코드 1)')
    parser.add_argument('--out')
    args = parser.parse_args()
    if urllib.parse.urlsplit(args.base_url).hostname not in LOCAL_HOSTS:
        parser.error('localhost 주소만 받는다: ' + args.base_url)

    data, extra = load_requests(args.requests), json.loads(args.extra)
    if args.smoke:
        plans = 0
        for command in data['commands'][:3]:
            result = send(args.base_url, build_body(data, command, args.model, extra), args.timeout)
            kind, value = parse_plan(result['body'])
            plans += kind == 'Plan'
            print('%.2fs %s %s %s' % (result['seconds'], result['error'] or kind, command['command'], str(value)[:300]))
        return 0 if plans else 1
    if not args.out:
        parser.error('--out이 필요하다')

    # 첫 요청은 모델을 올리는 시간이 섞이므로 따로 적고 표에서 뺀다.
    warmup = send(args.base_url, build_body(data, data['commands'][-1], args.model, extra), max(args.timeout, 600.0))
    if warmup['status'] != 200:
        sys.exit('첫 요청 실패: %s %s' % (warmup['error'], warmup['body'][:300]))
    before = prefix_cache(args.base_url)
    rows = run_accuracy(args, data, extra)
    middle = prefix_cache(args.base_url)
    levels = run_load(args, data, extra) if args.concurrency else []
    environment = {}
    if args.env:
        with open(args.env, encoding='utf-8') as f:
            environment = json.load(f)
    output = {'format': 1, 'profile': args.profile, 'model': args.model, 'extra': extra,
              'measuredAtUtc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
              'environment': environment,
              'promptHash': data['promptHash'], 'schemaHash': data['schemaHash'], 'warmupSeconds': round(warmup['seconds'], 2),
              'summary': summarize(rows), 'load': levels,
              'prefixCache': {'beforeAccuracy': before, 'afterAccuracy': middle, 'afterLoad': prefix_cache(args.base_url)}, 'answers': rows}
    with open(args.out, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(output, f, ensure_ascii=False, indent=1)
    print(json.dumps(output['summary'], ensure_ascii=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
