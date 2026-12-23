import type { Route } from './geo';

export interface RouteRow {
  id: number;
  name: string;
  kind: Route['kind'];
  stops: string;
  path: string;
}

export const parseRoute = (row: RouteRow): Route => ({
  id: row.id,
  name: row.name,
  kind: row.kind,
  stops: JSON.parse(row.stops),
  path: JSON.parse(row.path),
});
