from django.urls import path
from . import views

urlpatterns = [
    path('', views.SpanListView.as_view(), name='span-list'),
    path('span/<str:pk>/', views.SpanDetailView.as_view(), name='span-detail'),

    path('logs/', views.LogListView.as_view(), name='log-list'),

    # Используем <path:...> вместо <str:...>, чтобы разрешить любые символы, включая '/'
    path('variables/', views.VariableListView.as_view(), name='variable-list'),
    path('variables/<path:variable_name>/', views.VariableDetailView.as_view(), name='variable-detail'),

    path('v1/traces', views.receive_traces, name='receive-traces'),
    path('v1/logs', views.receive_logs, name='receive-logs'),
]