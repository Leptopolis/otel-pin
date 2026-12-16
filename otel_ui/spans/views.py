import json
from collections import defaultdict
from datetime import datetime

from django.http import JsonResponse
from django.views.decorators.csrf import csrf_exempt
from django.views.generic import ListView, DetailView

from .models import Span, SpanEvent, LogRecord


def parse_attributes(otel_attrs):
    result = {}
    for attr in otel_attrs or []:
        key = attr.get('key')
        value_dict = attr.get('value', {})

        if 'stringValue' in value_dict:
            result[key] = value_dict['stringValue']
        elif 'intValue' in value_dict:
            result[key] = int(value_dict['intValue'])
        elif 'boolValue' in value_dict:
            result[key] = value_dict['boolValue']
        elif 'doubleValue' in value_dict:
            result[key] = float(value_dict['doubleValue'])
        elif 'arrayValue' in value_dict:
            result[key] = value_dict['arrayValue']
    return result


@csrf_exempt
def receive_traces(request):
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)

    try:
        data = json.loads(request.body)

        for resource_span in data.get('resourceSpans', []):
            for scope_span in resource_span.get('scopeSpans', []):
                for span_data in scope_span.get('spans', []):
                    trace_id = span_data.get('traceId')
                    span_id = span_data.get('spanId')
                    name = span_data.get('name')

                    start_time_ns = int(span_data.get('startTimeUnixNano', 0))
                    end_time_ns = int(span_data.get('endTimeUnixNano', 0))

                    start_dt = datetime.fromtimestamp(start_time_ns / 1e9) if start_time_ns else datetime.now()
                    end_dt = datetime.fromtimestamp(end_time_ns / 1e9) if end_time_ns else None

                    attributes = parse_attributes(span_data.get('attributes', []))

                    span_obj, _ = Span.objects.update_or_create(
                        span_id=span_id,
                        defaults={
                            'trace_id': trace_id,
                            'name': name,
                            'start_time': start_dt,
                            'end_time': end_dt,
                            'attributes': attributes
                        }
                    )

                    for event_data in span_data.get('events', []):
                        event_time_ns = int(event_data.get('timeUnixNano', 0))
                        event_dt = datetime.fromtimestamp(event_time_ns / 1e9) if event_time_ns else datetime.now()
                        event_attrs = parse_attributes(event_data.get('attributes', []))

                        SpanEvent.objects.get_or_create(
                            span=span_obj,
                            name=event_data.get('name'),
                            time=event_dt,
                            attributes=event_attrs
                        )

        return JsonResponse({"status": "success"}, status=200)
    except Exception as e:
        print(f"Error parsing OTLP traces: {e}")
        return JsonResponse({"error": str(e)}, status=400)


@csrf_exempt
def receive_logs(request):
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)

    try:
        data = json.loads(request.body)

        for resource_log in data.get('resourceLogs', []):
            for scope_log in resource_log.get('scopeLogs', []):
                for log_data in scope_log.get('logRecords', []):
                    time_ns = int(log_data.get('timeUnixNano', 0))
                    timestamp = datetime.fromtimestamp(time_ns / 1e9) if time_ns > 0 else datetime.now()

                    severity = log_data.get('severityText', 'INFO')
                    body_dict = log_data.get('body', {})
                    body = body_dict.get('stringValue', '')
                    attributes = parse_attributes(log_data.get('attributes', []))

                    LogRecord.objects.create(
                        timestamp=timestamp,
                        severity=severity,
                        body=body,
                        attributes=attributes
                    )

        return JsonResponse({"status": "success"}, status=200)
    except Exception as e:
        print(f"Error parsing OTLP logs: {e}")
        return JsonResponse({"error": str(e)}, status=400)


class SpanListView(ListView):
    model = Span
    template_name = 'spans/span_list.html'
    context_object_name = 'spans'
    ordering = ['-start_time']


class SpanDetailView(DetailView):
    model = Span
    template_name = 'spans/span_detail.html'
    context_object_name = 'span'


class LogListView(ListView):
    model = LogRecord
    template_name = 'spans/log_list.html'
    context_object_name = 'logs'
    ordering = ['-timestamp']


def is_named_variable(symbol):
    """Возвращает True, если это реальная переменная/массив, а не <mem>/<stack/heap>"""
    if not symbol:
        return False
    return not symbol.startswith('<') and not symbol.startswith('0x')


class VariableListView(ListView):
    model = SpanEvent
    template_name = 'spans/variable_list.html'
    context_object_name = 'variables'

    def get_queryset(self):
        return SpanEvent.objects.none()

    def get_context_data(self, **kwargs):
        context = super().get_context_data(**kwargs)

        events = SpanEvent.objects.select_related('span').order_by('time')

        grouped = defaultdict(list)
        for ev in events:
            sym = ev.attributes.get("memory.symbol", "<unknown>")
            # Пропускаем безымянные адреса (<stack/heap>, <mem>, <mem @ 0x...>)
            if not is_named_variable(sym):
                continue
            grouped[sym].append(ev)

        variables_list = []
        for sym, ev_list in grouped.items():
            funcs = sorted({
                ev.span.func_name for ev in ev_list
                if ev.span is not None
            })

            variables_list.append({
                'name': sym,
                'count': len(ev_list),
                'functions': funcs,
                'last_time': ev_list[-1].time,
                'events': ev_list,
            })

        variables_list.sort(key=lambda x: x['count'], reverse=True)
        context['variables'] = variables_list
        return context


class VariableDetailView(DetailView):
    template_name = 'spans/variable_detail.html'
    context_object_name = 'variable_name'

    def get_object(self, queryset=None):
        return self.kwargs.get('variable_name')

    def get_context_data(self, **kwargs):
        context = super().get_context_data(**kwargs)
        variable_name = self.get_object()

        events = SpanEvent.objects.select_related('span').order_by('time')
        var_events = [
            ev for ev in events
            if ev.attributes.get("memory.symbol", "<unknown>") == variable_name
        ]

        func_stats = defaultdict(int)
        for ev in var_events:
            func_name = ev.span.func_name if ev.span else "<unknown>"
            func_stats[func_name] += 1

        context['events'] = var_events
        context['func_stats'] = sorted(
            [{'name': k, 'count': v} for k, v in func_stats.items()],
            key=lambda x: x['count'],
            reverse=True
        )
        return context