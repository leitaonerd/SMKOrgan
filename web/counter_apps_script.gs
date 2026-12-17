// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Guilherme Ruppert (OrganVave)
/*
 * The installs counter of the OrganVave site: a Google Apps Script web app that keeps the count in its script properties.
 *
 * Set it up once (the owner's Google account):
 *   1. script.google.com > New project > paste this whole file (replace the default code) > save.
 *   2. Deploy > New deployment > type "Web app": Execute as "Me", Who has access "Anyone" > Deploy. Allow the access.
 *   3. Copy the Web app URL (it ends in /exec) into COUNTER_URL in web/site_landing.html, then publish the site.
 *
 * GET ?action=inc&model=FM-1_800   adds one finished install of that model, returns the totals
 * GET ?action=get                  returns the totals: { "total": N, "byModel": { "FM-1_800": N, ... } }
 */

function doGet(e) {
  const p = (e && e.parameter) || {};
  const props = PropertiesService.getScriptProperties();
  if (p.action === "inc") {
    const model = String(p.model || "").toUpperCase();
    if (!/^[A-Z0-9_.-]{1,32}$/.test(model)) return out({ error: "model" });
    const lock = LockService.getScriptLock();
    lock.waitLock(10000);
    try {
      props.setProperty("n:" + model, String(Number(props.getProperty("n:" + model) || 0) + 1));
    } finally {
      lock.releaseLock();
    }
  }
  return out(totals(props));
}

function totals(props) {
  const all = props.getProperties();
  const byModel = {};
  let total = 0;
  for (const k in all) {
    if (k.indexOf("n:") === 0) {
      const n = Number(all[k]);
      byModel[k.slice(2)] = n;
      total += n;
    }
  }
  return { total: total, byModel: byModel };
}

function out(obj) {
  return ContentService.createTextOutput(JSON.stringify(obj)).setMimeType(ContentService.MimeType.JSON);
}
