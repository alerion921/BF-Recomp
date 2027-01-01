'use strict';
const assert = require('node:assert/strict');
const test = require('node:test');
const { publish } = require('./publish-release');

const zip = 'BFBC2-Remastered.zip';
const original = { id: 1, name: zip, digest: 'sha256:old' };
const other = { id: 2, name: 'notes.txt' };

function repository() {
  const release = { id: 10, tag_name: 'Release', body: 'Keep these notes', name: 'Original title',
    html_url: 'release-url', assets: [{ ...original }, other] };
  const state = {
    release, tag: 'old', main: { sha: 'merge', tree: 'tested' }, uploads: 0,
    run(head = 'upgrade') {
      return publish(head, 'pending.zip', 'sha256:new', request, () => {
        state.uploads++;
        release.assets.push({ id: 3, name: 'pending.zip', state: 'uploaded', digest: 'sha256:new' });
        state.afterUpload?.();
      });
    },
  };
  function request(endpoint, method = 'GET', body) {
    if (method === 'GET') {
      switch (endpoint) {
        case 'branches/main': return { ...state.main };
        case 'branches/RexGlue-0.15-upgrade': return { sha: 'upgrade', tree: 'tested' };
        case 'git/matching-refs/tags/Release': return [{ ref: 'refs/tags/Release', object: { sha: state.tag, type: 'commit' } }];
        case 'releases?per_page=100': return [[structuredClone(release)]];
        case 'releases/latest':
        case 'releases/10': return structuredClone(release);
      }
    }
    if (endpoint.startsWith('releases/assets/')) {
      const asset = release.assets.find(a => endpoint === `releases/assets/${a.id}`);
      assert.ok(asset);
      if (method === 'DELETE') return release.assets.splice(release.assets.indexOf(asset), 1);
      assert.equal(method, 'PATCH');
      assert.ok(!release.assets.some(a => a.name === body.name));
      return Object.assign(asset, body);
    }
    assert.equal(method, 'PATCH');
    if (endpoint === 'releases/10') return Object.assign(release, body);
    assert.equal(endpoint, 'git/refs/tags/Release');
    assert.equal(body.force, false);
    if (state.rejectTag) throw new Error('Tag update rejected');
    state.tag = body.sha;
    if (state.lostResponse) throw new Error('Connection closed');
  }
  return state;
}

test('only a current tip and manually synchronized trees may upload', () => {
  const repo = repository();
  assert.throws(() => repo.run('stale'), /latest pushed/);
  repo.main.tree = 'different';
  assert.throws(() => repo.run(), /Merge the tested upgrade manually/);
  assert.throws(() => repo.run('merge'), /Merge the tested upgrade manually/);
  assert.equal(repo.uploads, 0);
});

test('a bad digest, moving branch or rejected tag leaves the previous download in place', () => {
  for (const change of [
    repo => { repo.release.assets.at(-1).digest = 'wrong'; },
    repo => { repo.main.sha = 'another-merge'; },
    repo => { repo.rejectTag = true; },
  ]) {
    const repo = repository();
    repo.afterUpload = () => change(repo);
    assert.throws(() => repo.run(), /SHA-256|changed during upload|Tag update rejected/);
    assert.equal(repo.tag, 'old');
    assert.deepEqual(repo.release.assets, [original, other]);
  }
});

test('publish the main merge commit and retain notes and other assets even if the tag response is lost', () => {
  for (const head of ['upgrade', 'merge']) {
    const repo = repository();
    repo.lostResponse = head === 'merge';
    assert.equal(repo.run(head), 'release-url');
    assert.equal(repo.tag, 'merge');
    assert.equal(repo.release.make_latest, 'true');
    assert.equal(repo.release.name, 'Original title');
    assert.equal(repo.release.body, 'Keep these notes');
    assert.deepEqual(repo.release.assets, [other, { id: 3, name: zip, state: 'uploaded', digest: 'sha256:new' }]);
  }
});
