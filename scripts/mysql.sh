#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
umask 077
mkdir -p .state
source scripts/env.sh
base="${FACE_PREFIX:-}/usr"
data="$PWD/.state/data"
admin=(mysql --no-defaults --protocol=socket -uroot --socket="$FACE_SOCKET")
if [[ ${1:-start} == stop ]]; then
  "${admin[@]}" -e 'SHUTDOWN'
  exit
fi
if ! "${admin[@]}" -e "SELECT 1" >/dev/null 2>&1; then
  opts=(--no-defaults --basedir="$base" --datadir="$data" --lc-messages-dir="$base/share/mysql" --secure-file-priv=NULL --mysqlx=OFF --skip-networking --pid-file="$PWD/.state/mysql.pid" --socket="$FACE_SOCKET" --log-error="$PWD/.state/mysql.log" --skip-log-bin)
  if [[ ! -d "$data/mysql" ]]; then
    mkdir -p "$data"
    mysqld "${opts[@]}" --initialize-insecure
  fi
  mysqld "${opts[@]}" --daemonize
fi
renew=0
if [[ ! -s .state/pass ]]; then
  renew=1
  python3 -c 'import secrets;print(secrets.token_hex(24))' > .state/pass
fi
source scripts/env.sh
[[ "$FACE_PASS" =~ ^[0-9a-f]{48}$ ]] || { echo 'Invalid application secret file' >&2; exit 1; }
"${admin[@]}" <<SQL
SELECT VERSION();
CREATE DATABASE IF NOT EXISTS face_lab CHARACTER SET utf8mb4;
CREATE USER IF NOT EXISTS 'face_app'@'localhost' IDENTIFIED BY '$FACE_PASS';
GRANT SELECT,INSERT,UPDATE,DELETE ON face_lab.* TO 'face_app'@'localhost';
SQL
if ((renew)); then
  "${admin[@]}" <<SQL
ALTER USER 'face_app'@'localhost' IDENTIFIED BY '$FACE_PASS';
SQL
fi
"${admin[@]}" face_lab < sql/schema.sql
if [[ $("${admin[@]}" -NB -e "SELECT IS_NULLABLE FROM information_schema.columns WHERE table_schema='face_lab' AND table_name='attendance' AND column_name='check_time'") == YES ]]; then
  "${admin[@]}" face_lab -e 'ALTER TABLE attendance MODIFY check_time TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP'
fi
if [[ $("${admin[@]}" -NB -e "SELECT COUNT(*) FROM information_schema.columns WHERE table_schema='face_lab' AND table_name='user_info' AND column_name='role'") == 0 ]]; then
  "${admin[@]}" face_lab -e "ALTER TABLE user_info ADD COLUMN role ENUM('normal','admin') NOT NULL DEFAULT 'normal'"
  "${admin[@]}" face_lab -e "UPDATE user_info SET role = IF(is_admin=1, 'admin', 'normal')"
fi
if [[ $("${admin[@]}" -NB -e "SELECT CHARACTER_MAXIMUM_LENGTH FROM information_schema.columns WHERE table_schema='face_lab' AND table_name='face_features' AND column_name='feature_path'") -lt 255 ]]; then
  "${admin[@]}" face_lab -e 'ALTER TABLE face_features MODIFY feature_path VARCHAR(255) NOT NULL'
fi
if [[ $("${admin[@]}" -NB -e "SELECT COUNT(*) FROM information_schema.columns WHERE table_schema='face_lab' AND table_name='face_features' AND column_name='feature_blob'") == 0 ]]; then
  "${admin[@]}" face_lab -e 'ALTER TABLE face_features ADD COLUMN feature_blob BLOB NULL'
fi
if [[ $("${admin[@]}" -NB -e "SELECT COUNT(*) FROM information_schema.statistics WHERE table_schema='face_lab' AND table_name='attendance' AND index_name='idx_attendance_user_time'") == 0 ]]; then
  "${admin[@]}" face_lab -e 'ALTER TABLE attendance ADD INDEX idx_attendance_user_time (user_id, check_time)'
fi
echo "MySQL ready"
