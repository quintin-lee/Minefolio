############################################################
# Global arguments
############################################################

ARG UBUNTU_VERSION=24.04
ARG NODE_VERSION=20.18-bookworm-slim
ARG NGINX_VERSION=1.27-alpine

# 构建期 DNS 绕过: 宿主机 /etc/resolv.conf 含 IPv6 link-local nameserver
# (如 fe80::1%wlp5s0) 时, Docker 内嵌 DNS (127.0.0.11) 无法向上游转发,
# 构建容器内解析任何域名都会报 "Temporary failure resolving"。
# 构建容器内 /etc/hosts 与 /etc/resolv.conf 均为只读, 无法直接改写。
# 因此仓库根目录的 hosts 文件通过
#   RUN --mount=type=bind,source=hosts,target=/etc/hosts ...
# 挂载进每个需要联网的 RUN(apt/git/cmake-FetchContent/npm/curl),
# 完全绕开 DNS, 确定性解析国内镜像。
# 镜像 IP 变更时只需更新 ./hosts 文件。


############################################################
# Stage 1: C backend build
############################################################

FROM ubuntu:${UBUNTU_VERSION} AS backend-build


ARG HTTP_PROXY
ARG HTTPS_PROXY
ARG ALL_PROXY

ARG GITHUB_PROXY=""
ARG APT_MIRROR=""
# PostgreSQL 支持: 默认安装 libpq, 构建期编入 csilk 的 postgres 驱动,
# 运行期安装 libpq5。无需额外 build-arg。


ENV DEBIAN_FRONTEND=noninteractive \
    HTTP_PROXY=${HTTP_PROXY} \
    HTTPS_PROXY=${HTTPS_PROXY} \
    ALL_PROXY=${ALL_PROXY} \
    http_proxy=${HTTP_PROXY} \
    https_proxy=${HTTPS_PROXY}



############################################################
# apt proxy
############################################################

RUN if [ -n "${HTTP_PROXY}" ]; then \
    echo "Acquire::http::Proxy \"${HTTP_PROXY}\";" \
    > /etc/apt/apt.conf.d/80proxy ; \
    fi



############################################################
# Build dependencies
############################################################

RUN --mount=type=cache,target=/var/cache/apt \
    --mount=type=bind,source=hosts,target=/etc/hosts \
    if [ -n "${APT_MIRROR}" ]; then \
      sed -i "s@archive.ubuntu.com@${APT_MIRROR}@g; s@security.ubuntu.com@${APT_MIRROR}@g; s@ports.ubuntu.com@${APT_MIRROR}@g" /etc/apt/sources.list.d/ubuntu.sources /etc/apt/sources.list 2>/dev/null || true; \
    fi \
    && rm -f /etc/apt/apt.conf.d/80proxy \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
    build-essential \
    gcc-14 \
    g++-14 \
    cmake \
    git \
    pkg-config \
    libuv1-dev \
    libyaml-dev \
    libsqlite3-dev \
    libssl-dev \
    libcurl4-openssl-dev \
    libnghttp2-dev \
    zlib1g-dev \
    libpq-dev \
    curl \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*



############################################################
# Compiler
############################################################

ENV CC=gcc-14 \
    CXX=g++-14



############################################################
# Git proxy
############################################################

RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    git config --global http.version HTTP/1.1 \
    && git config --global http.lowSpeedLimit 0 \
    && if [ -n "${HTTP_PROXY}" ]; then \
    git config --global http.proxy ${HTTP_PROXY}; \
    git config --global https.proxy ${HTTPS_PROXY}; \
    fi \
    && if [ -n "${GITHUB_PROXY}" ]; then \
    git config --global url.${GITHUB_PROXY}.insteadOf https://github.com/; \
    fi




############################################################
# Build backend
############################################################

WORKDIR /src

COPY backend ./backend

# 预取 csilk 的 FetchContent 依赖(csilk 的 cmake/dependencies.cmake 会拉取 llhttp/yyjson/nghttp2)
# 仅当本地存在 deps/ 时复制进容器（以必定存在的 hosts 作锚点 + 通配符 deps*，避免 CI 无 deps/ 时 COPY 失败）；
# CI 等无本地 deps 场景下仅会复制锚点 hosts 并在下一步清除，随后自动回退到 git clone
COPY hosts deps* ./deps/

RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    rm -f /src/deps/hosts \
    && mkdir -p /src/deps \
    && cd /src/deps \
    && (test -d csilk || git clone --depth 1 -b v2.0.3 https://github.com/csilk-dev/csilk.git csilk) \
    && (test -d csilk-ai || git clone --depth 1 -b v2.1.1 https://github.com/csilk-dev/csilk-ai.git csilk-ai) \
    && (test -d cmod || git clone --depth 1 -b v0.1.0 https://github.com/csilk-dev/cmod.git cmod) \
    && (test -d llhttp || git clone --depth 1 -b release/v9.4.1 https://github.com/nodejs/llhttp.git llhttp) \
    && (test -d yyjson || git clone --depth 1 -b 0.12.0 https://github.com/ibireme/yyjson.git yyjson) \
    && (test -d nghttp2 || git clone --depth 1 -b v1.61.0 https://github.com/nghttp2/nghttp2.git nghttp2)

RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    cmake \
    -S backend \
    -B backend/build \
    -G "Unix Makefiles" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_STATIC_LIBS=ON \
    -DCSILK_BUILD_SHARED=OFF \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    -DFETCHCONTENT_SOURCE_DIR_CSILK=/src/deps/csilk \
    -DMINEFOLIO_CSILK_AI_SOURCE_DIR=/src/deps/csilk-ai \
    -DMINEFOLIO_CMOD_SOURCE_DIR=/src/deps/cmod \
    -DFETCHCONTENT_SOURCE_DIR_LLHTTP=/src/deps/llhttp \
    -DFETCHCONTENT_SOURCE_DIR_YYJSON=/src/deps/yyjson \
    -DFETCHCONTENT_SOURCE_DIR_NGHTTP2=/src/deps/nghttp2 \
    && cmake \
    --build backend/build \
    --parallel $(nproc)

RUN strip backend/build/minefolio \
    && strip backend/build/reset-password \
    && strip backend/build/delete-user \
    && mkdir -p /src/backend/build/lib-dist \
    && touch /src/backend/build/lib-dist/.keep \
    && cp -a /src/backend/build/*.so* /src/backend/build/lib-dist/ 2>/dev/null || true


# Download swagger-ui distribution (csilk share/swagger-ui contains only placeholders).
# 主源 registry.npmjs.org tgz (npm 官方 registry, GitHub runner 直连稳定);
# 回退源 registry.npmmirror.com tgz (国内镜像, 经 hosts 固定 IP 挂载)。
# 两级独立 RUN, 主源失败不影响回退; 回退也失败才报错退出。
RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    SWAGGER_SHA512="ef9b6d64d69808ba053e7a333d9713514ea64b7c0a4fc97b58b8d4e732521c57896b6de2e6fb67cdee888829788c330f7904d7557220a2fab8335d4d35f42f48" \
    && mkdir -p /src/deps/csilk/share/swagger-ui \
    && { { curl --noproxy '*' -fsSL -o /tmp/swagger-ui-dist.tgz \
                https://registry.npmjs.org/swagger-ui-dist/-/swagger-ui-dist-5.32.6.tgz \
           && printf '%s  /tmp/swagger-ui-dist.tgz\n' "${SWAGGER_SHA512}" | sha512sum -c -; } \
         || { echo "WARN: npmjs primary failed, trying npmmirror"; \
              curl --noproxy '*' -fsSL -o /tmp/swagger-ui-dist.tgz \
                  https://registry.npmmirror.com/swagger-ui-dist/-/swagger-ui-dist-5.32.6.tgz \
              && printf '%s  /tmp/swagger-ui-dist.tgz\n' "${SWAGGER_SHA512}" | sha512sum -c -; } \
         || { echo "ERROR: all swagger-ui sources failed"; exit 1; }; } \
    && mkdir -p /tmp/swagger-ui-extract \
    && tar -xzf /tmp/swagger-ui-dist.tgz -C /tmp/swagger-ui-extract \
    && cp -r "$(find /tmp/swagger-ui-extract -type d -name package | head -1)"/* /src/deps/csilk/share/swagger-ui/ \
    && rm -rf /tmp/swagger-ui-dist.tgz /tmp/swagger-ui-extract \
    && ls /src/deps/csilk/share/swagger-ui/




############################################################
# Stage 2: Frontend build
############################################################

FROM node:${NODE_VERSION} AS frontend-build


ARG HTTP_PROXY
ARG HTTPS_PROXY

ARG NPM_REGISTRY=https://registry.npmjs.org


ENV HTTP_PROXY=${HTTP_PROXY} \
    HTTPS_PROXY=${HTTPS_PROXY}



WORKDIR /app/frontend
COPY frontend/package.json frontend/package-lock.json ./

RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    npm ci --registry=${NPM_REGISTRY}

COPY frontend ./

ENV PATH="/app/frontend/node_modules/.bin:$PATH"

RUN npm run build
############################################################
# Stage 3: nginx
############################################################

FROM nginx:${NGINX_VERSION} AS nginx

COPY nginx/minefolio.docker.conf /etc/nginx/conf.d/default.conf

COPY --from=frontend-build /app/frontend/dist /opt/minefolio/frontend/dist



############################################################
# Stage 4: Runtime
############################################################

FROM ubuntu:${UBUNTU_VERSION} AS runtime



#
# IMPORTANT:
# 不继承任何 build proxy
#

ENV DEBIAN_FRONTEND=noninteractive



############################################################
# Runtime packages
############################################################

# 运行时包：
# - 核心 C 服务依赖 (libuv1/libyaml/libsqlite3/...) + tini/curl (健康检查)
# - python3: 供 stdio transport 的 .py MCP server 解释器 (mcp_client.c 自动注入 python3)
#
# stdio MCP server 由 fork+execve 在容器内拉起 (mcp_client.c), 解释器缺失则 spawn 失败。
# .js MCP server 需要 node+npx (见下方 Node.js 安装段); .py 需要 python3; .sh 需 bash (已内置)。

ARG APT_MIRROR=""

RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    if [ -n "${APT_MIRROR}" ]; then \
      sed -i "s@archive.ubuntu.com@${APT_MIRROR}@g; s@security.ubuntu.com@${APT_MIRROR}@g; s@ports.ubuntu.com@${APT_MIRROR}@g" /etc/apt/sources.list.d/ubuntu.sources /etc/apt/sources.list 2>/dev/null || true; \
    fi \
    && rm -f /etc/apt/apt.conf.d/80proxy \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
    tzdata \
    libuv1 \
    libyaml-0-2 \
    libsqlite3-0 \
    libssl3 \
    libcurl4 \
    zlib1g \
    libnghttp2-14 \
    libpq5 \
    ca-certificates \
    tini \
    curl \
    python3 \
    poppler-utils \
    unzip \
    && rm -rf /var/lib/apt/lists/*

# Node.js 20 + npm + npx (供 stdio transport 的 .js MCP server 解释器; mcp_client.c 自动注入 node)
# 取自 tuna 的 nodejs-release 镜像 (nodejs 官方二进制 tarball, hosts 已固定 101.6.15.130 可达),
# 与前端构建 node:20 对齐。Ubuntu 24.04 apt 自带 nodejs 为 EOL 的 v18 且无 npx, 故不直接用 apt。
# 解包后把 bin/lib/include/share 拷入 /usr/local (node/npm/npx 为真实文件, 非软链), 再删临时目录,
# 使 node/npm/npx 进入默认 PATH, resolve_exec_on_path() 可解析; 同时不保留 tarball 冗余目录减小镜像体积。
# 用 .tar.gz (gzip 为 tar 内置解压), 无需额外 xz 包; Ubuntu 24.04 默认 tar 无 xz 解压器。
ARG TARGETARCH
ARG NODE_VERSION=20.18.1
ARG NODE_DIST_URL=https://nodejs.org/dist
RUN --mount=type=bind,source=hosts,target=/etc/hosts \
    set -eu; \
    arch="${TARGETARCH:-$(dpkg --print-architecture)}"; \
    case "$arch" in \
      amd64) node_arch="x64"; node_sha256="259e5a8bf2e15ecece65bd2a47153262eda71c0b2c9700d5e703ce4951572784" ;; \
      arm64) node_arch="arm64"; node_sha256="73cd297378572e0bc9dfc187c5ec8cca8d43aee6a596c10ebea1ed5f9ec682b6" ;; \
      *) echo "ERROR: unsupported arch: $arch" >&2; exit 1 ;; \
    esac; \
    { curl --noproxy '*' -fsSL -o /tmp/node.tar.gz \
        "${NODE_DIST_URL}/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-${node_arch}.tar.gz" \
      && printf '%s  /tmp/node.tar.gz\n' "${node_sha256}" | sha256sum -c -; } \
    || { echo "WARN: primary NODE_DIST_URL failed, trying tuna mirror"; \
         curl --noproxy '*' -fsSL -o /tmp/node.tar.gz \
           "https://mirrors.tuna.tsinghua.edu.cn/nodejs-release/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-${node_arch}.tar.gz" \
         && printf '%s  /tmp/node.tar.gz\n' "${node_sha256}" | sha256sum -c -; } \
    && tar -xzf /tmp/node.tar.gz -C /opt \
    && cp -a "/opt/node-v${NODE_VERSION}-linux-${node_arch}/bin" /usr/local/ \
    && cp -a "/opt/node-v${NODE_VERSION}-linux-${node_arch}/lib" /usr/local/ \
    && cp -a "/opt/node-v${NODE_VERSION}-linux-${node_arch}/include" /usr/local/ \
    && cp -a "/opt/node-v${NODE_VERSION}-linux-${node_arch}/share" /usr/local/ \
    && rm -rf "/opt/node-v${NODE_VERSION}-linux-${node_arch}" /tmp/node.tar.gz \
    && node --version && npm --version && npx --version



############################################################
# Application
############################################################

COPY --from=backend-build \
    /src/backend/build/lib-dist/ \
    /usr/local/lib/

RUN ldconfig || true

WORKDIR /app



COPY --from=backend-build \
    /src/backend/build/minefolio \
    /app/minefolio

# 运维工具：重置用户密码 / 关闭 2FA（与 minefolio 同目录，便于 docker exec）
COPY --from=backend-build \
    /src/backend/build/reset-password \
    /app/reset-password

# 运维工具：安全删除用户及相关数据（与 minefolio 同目录，便于 docker exec）
COPY --from=backend-build \
    /src/backend/build/delete-user \
    /app/delete-user



COPY --from=backend-build \
    /src/backend/build/config \
    /app/config



COPY --from=backend-build \
    /src/backend/build/sql \
    /app/sql



COPY --from=frontend-build \
    /app/frontend/dist \
    /app/frontend/dist



COPY --from=backend-build \
    /src/deps/csilk/share \
    /app/share

COPY --from=backend-build \
    /src/deps/csilk/share/swagger-ui \
    /src/deps/csilk/share/swagger-ui

# Canonical OpenAPI 3.1 document served at GET /openapi.json when ENABLE_OPENAPI=1.
COPY docs/openapi/openapi.json /app/share/openapi.json


# NOTE: llhttp is built STATICALLY via FetchContent in the Docker build
# (csilk cmake/dependencies.cmake sets LLHTTP_BUILD_STATIC_LIBS ON when no
# system llhttp is found), so the runtime image needs no libllhttp shared lib.

############################################################
# User
############################################################

# --create-home 必须显式指定：useradd --system 按语义默认不创建主目录，而运行时
# USER minefolio 的 HOME=/home/minefolio 指向该目录。/home 属 root，uid 10001 无法创建，
# 导致 npx 版 MCP stdio preset（如 @modelcontextprotocol/server-memory）在 mkdir HOME
# 建缓存时直接 EACCES（npm error code EACCES / path /home/minefolio）。
RUN mkdir -p /app/data \
    && useradd \
    --system \
    --uid 10001 \
    --create-home \
    minefolio \
    && chown -R minefolio:minefolio /app



USER minefolio



############################################################
# Environment
############################################################

ENV MINEFOLIO_DB_DSN=/app/data/minefolio.db \
    npm_config_cache=/app/data/.npm



EXPOSE 8080



############################################################
# Healthcheck
############################################################

HEALTHCHECK \
    --interval=30s \
    --timeout=5s \
    --start-period=10s \
    CMD curl -fsS http://127.0.0.1:8080/readyz >/dev/null || exit 1



############################################################
# Start
############################################################

ENTRYPOINT ["/usr/bin/tini","--"]


CMD ["/app/minefolio"]
