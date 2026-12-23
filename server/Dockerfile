FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    TZ=Africa/Cairo \
    PORT=8080

WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt

COPY app.py .

# Store the SQLite database on a mounted volume so it survives container rebuilds.
VOLUME ["/app/data"]
EXPOSE 8080

CMD ["python", "app.py"]
