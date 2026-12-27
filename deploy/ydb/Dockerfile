FROM python:3.12-slim
RUN pip install --no-cache-dir ydb==3.39.0
COPY deploy/ydb/migrate.py /athena/migrate.py
COPY services/auth/ydb/migrations /athena/auth
COPY services/link_short/ydb/migrations /athena/link_short
COPY services/agenthub/ydb/migrations /athena/agenthub
ENTRYPOINT ["python", "/athena/migrate.py", "/athena/auth", "/athena/link_short", "/athena/agenthub"]
