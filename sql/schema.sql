-- Face Attendance System v1.0 MySQL Schema
-- Tables: user_info (with explicit role), face_features (VARCHAR(255) path + 1056-byte BLOB),
-- and attendance (indexed on user_id, check_time).
CREATE TABLE IF NOT EXISTS user_info (
  id INT AUTO_INCREMENT PRIMARY KEY,
  username VARCHAR(50) CHARACTER SET ascii COLLATE ascii_bin NOT NULL UNIQUE,
  salt VARCHAR(30) NOT NULL,
  encrypted_password VARCHAR(120) NOT NULL,
  is_admin BOOLEAN NOT NULL DEFAULT 0,
  role ENUM('normal','admin') NOT NULL DEFAULT 'normal'
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS face_features (
  id INT AUTO_INCREMENT PRIMARY KEY,
  user_id INT NOT NULL UNIQUE,
  feature_path VARCHAR(255) NOT NULL,
  feature_blob BLOB NULL,
  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (user_id) REFERENCES user_info(id)
) ENGINE=InnoDB;
CREATE TABLE IF NOT EXISTS attendance (
  id INT AUTO_INCREMENT PRIMARY KEY,
  user_id INT NOT NULL,
  check_time TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,
  INDEX idx_attendance_user_time (user_id, check_time),
  FOREIGN KEY (user_id) REFERENCES user_info(id)
) ENGINE=InnoDB;
