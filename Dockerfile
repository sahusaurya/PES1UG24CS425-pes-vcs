FROM ubuntu:22.04

RUN apt-get update && apt-get install -y \
    gcc \
    build-essential \
    libssl-dev \
    make \
    git \
    vim \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /app

CMD ["bash"]
