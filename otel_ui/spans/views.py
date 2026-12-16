import json
import time
from collections import defaultdict
from datetime import datetime

from django.http import JsonResponse
from django.views.decorators.csrf import csrf_exempt
from django.views.generic import ListView, DetailView

from .models import Span, SpanEvent, LogRecord


# ------------------------------------------------------------------------------
# Приём спанов (простой JSON от otel_helper)
# ------------------------------------------------------------------------------
@csrf_exempt
def receive_span(request):
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)

    try:
        data = json.loads(request.body)

        func = data.get('function', 'unknown')
        span_id = str(data.get('span_id', f"{time.time()}"))
        thread_id = int(data.get('thread_id', 0))
        start_time = float(data.get('start_time', time.time()))
        end_time = data.get('end_time')
        if end_time is not None:
            end_time = float(end_time)

        start_dt = datetime.fromtimestamp(start_time)
        end_dt = datetime.fromtimestamp(end_time) if end_time else None

        span_obj, _ = Span.objects.update_or_create(
            span_id=span_id,
            defaults={
                'trace_id': span_id,
                'name': f"memwrite.{func}",
                'start_time': start_dt,
                'end_time': end_dt,
                'attributes': {
                    'memory.function': func,
                    'thread.id': thread_id,
                }
            }
        )

        for ev in data.get('events', []):
            ev_time = float(ev.get('time', start_time))
            SpanEvent.objects.create(
                span=span_obj,
                name='memory.write',
                time=datetime.fromtimestamp(ev_time),
                attributes={
                    'memory.symbol': ev.get('symbol', '<mem>'),
                    'memory.address': int(ev.get('address', 0)),
                    'memory.value': int(ev.get('value', 0)),
                    'memory.size': int(ev.get('size', 0)),
                }
            )

        return JsonResponse({"status": "ok"}, status=200)
    except Exception as e:
        print(f"Error in receive_span: {e}")
        return JsonResponse({"error": str(e)}, status=400)


# ------------------------------------------------------------------------------
# Приём логов (пакетом от otel_helper)
# ------------------------------------------------------------------------------
@csrf_exempt
def receive_logs_batch(request):
    if request.method != 'POST':
        return JsonResponse({"error": "Only POST allowed"}, status=405)

    try:
        data = json.loads(request.body)

        for item in data.get('logs', []):
            t = float(item.get('time', time.time()))
            LogRecord.objects.create(
                timestamp=datetime.fromtimestamp(t),
                severity='INFO',
                body='Memory write detected',
                attributes={
                    'memory.function': item.get('function', 'unknown'),
                    'memory.symbol': item.get('symbol', '<mem>'),
                    'memory.address': int(item.get('address', 0)),
                    'memory.value': int(item.get('value', 0)),
                    'memory.size': int(item.get('size', 0)),
                    'thread.id': int(item.get('thread_id', 0)),
                }
            )

        return JsonResponse({"status": "ok"}, status=200)
    except Exception as e:
        print(f"Error in receive_logs_batch: {e}")
        return JsonResponse({"error": str(e)}, status=400)


# ------------------------------------------------------------------------------
# Страницы интерфейса (без изменений)
# ------------------------------------------------------------------------------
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