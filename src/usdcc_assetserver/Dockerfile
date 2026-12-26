# The asset server of docs/in-progress/ASSET_SERVER.md, in a container.
#
#   docker build -t usdcc-assetserver src/usdcc_assetserver
#   docker run --rm -e USDCC_ASSETSERVER_STORE_ACCESS_KEY -e USDCC_ASSETSERVER_STORE_SECRET_KEY usdcc-assetserver \
#       setup --store http://store:9000 --library show --events arn:rustfs:sqs:us-east-1:primary:webhook
#   docker run -v assetserver-state:/state -p 8443:8443 -e … usdcc-assetserver \
#       serve --store http://store:9000 --library show --state /state
#
# compose.yaml starts it beside RustFS.
FROM python:3.13-slim

WORKDIR /opt/usdcc_assetserver
COPY requirements.txt ./
RUN pip install --no-cache-dir -r requirements.txt
COPY pyproject.toml README.md ./
COPY usdcc_assetserver ./usdcc_assetserver
RUN pip install --no-cache-dir --no-deps . && useradd --system --home /state assets && mkdir -p /state && chown assets /state
USER assets
# The index and the logins.
VOLUME /state
EXPOSE 8443
ENTRYPOINT ["usdcc-assetserver"]
CMD ["--help"]
