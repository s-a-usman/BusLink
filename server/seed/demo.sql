-- Pretend buses for local work with the simulator. Never run this on the live database.
INSERT OR IGNORE INTO vehicles (id, name, plate, public, route_id) VALUES
  (1, 'Bus 01', '', 1, 1), (2, 'Bus 02', '', 1, 1), (3, 'Bus 03', '', 1, 1),
  (4, 'Bus 04', '', 1, NULL), (5, 'Bus 05', '', 0, 1);
INSERT OR IGNORE INTO devices (id, vehicle_id, registered_at) VALUES
  ('BL-001', 1, 1), ('BL-002', 2, 1), ('BL-003', 3, 1), ('BL-004', 4, 1), ('BL-005', 5, 1);
