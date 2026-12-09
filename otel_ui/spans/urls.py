from django.urls import path
from . import views

urlpatterns = [
    path('', views.SpanListView.as_view(), name='span-list'),
    path('span/<str:pk>/', views.SpanDetailView.as_view(), name='span-detail'),
    path('logs/', views.LogListView.as_view(), name='log-list'),       # <-- Новый маршрут
    path('v1/traces', views.receive_traces, name='receive-traces'),
    path('v1/logs', views.receive_logs, name='receive-logs'),          # <-- Новый маршрут
]