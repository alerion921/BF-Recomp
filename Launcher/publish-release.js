// Maintainer-side only. GitHub CLI owns authentication; no token is read or packaged here.
'use strict';
const { execFileSync } = require('child_process');
const path = require('path');
const { sha256File } = require('./lib/util');

const repo = 'alerion921/BF-Recomp';
const tag = 'Release';
const zip = 'BFBC2-Remastered.zip';
const upgrade = 'RexGlue-0.15-upgrade';

function gh(args, input) {
  return execFileSync('gh.exe', args, {
    cwd: path.resolve(__dirname, '..'), encoding: 'utf8', input, stdio: ['pipe', 'pipe', 'inherit'],
    maxBuffer: 16 * 1024 * 1024,
  }).trim();
}

function api(endpoint, method = 'GET', body, ...flags) {
  const args = ['api', '--hostname', 'github.com', `repos/${repo}/${endpoint}`, '--method', method, ...flags];
  if (body) args.push('--input', '-');
  const response = gh(args, body ? JSON.stringify(body) : undefined);
  return response ? JSON.parse(response) : null;
}

function releaseTarget(head, request) {
  const tip = branch => request(`branches/${branch}`, 'GET', null, '--jq', '{sha:.commit.sha,tree:.commit.commit.tree.sha}');
  const tested = tip(upgrade), main = tip('main');
  if (!tested.sha || !main.sha || (head !== tested.sha && head !== main.sha))
    throw new Error(`Check out the latest pushed ${upgrade} or main before publishing.`);
  // A manual merge normally has a different commit ID but the same files.
  if (!main.tree || main.tree !== tested.tree)
    throw new Error(`main and ${upgrade} have different files. Merge the tested upgrade manually before publishing.`);
  return main.sha;
}

function publish(head, pendingName, digest, request, upload) {
  const target = releaseTarget(head, request);
  const ref = `refs/tags/${tag}`;
  const readTag = () => request(`git/matching-refs/tags/${tag}`).find(r => r.ref === ref)?.object;
  const before = readTag();
  if (before && before.type !== 'commit') throw new Error('Refusing to replace an annotated Release tag.');

  const releases = request('releases?per_page=100', 'GET', null, '--paginate', '--slurp').flat()
    .filter(r => r.tag_name === tag);
  if (releases.length > 1) throw new Error('More than one release or draft uses the Release tag. Check GitHub first.');
  const release = releases[0] || request('releases', 'POST', {
    tag_name: tag, target_commitish: target, name: 'BFBC2 Remastered', draft: true,
  });
  if (release.immutable) throw new Error('The Release page is immutable. Its tag and ZIP cannot be replaced.');
  const endpoint = `releases/${release.id}`;
  const asset = id => `releases/assets/${id}`;
  const rename = (id, name) => request(asset(id), 'PATCH', { name });
  const current = r => r.assets.find(a => a.name === zip);
  const previous = current(release);
  const backup = `previous-${pendingName}`;
  let staged, keepUpload = false;
  try {
    // --clobber deletes the working download before attempting the upload.
    upload();
    const live = request(endpoint);
    staged = live.assets.find(a => a.name === pendingName);
    if (!staged || staged.state !== 'uploaded' || staged.digest !== digest)
      throw new Error('GitHub did not confirm the uploaded ZIP and its SHA-256.');
    if (live.tag_name !== tag || live.immutable || current(live)?.id !== previous?.id ||
        readTag()?.sha !== before?.sha || releaseTarget(head, request) !== target)
      throw new Error('The release, tag or branch changed during upload. Check GitHub before retrying.');

    if (previous) rename(previous.id, backup);
    rename(staged.id, zip);
    // A lost response is not a rejected tag update. Don't restore an old ZIP under a new tag.
    keepUpload = true;
    if (before?.sha !== target) {
      try {
        if (before) request(`git/${ref}`, 'PATCH', { sha: target, force: false });
        else request('git/refs', 'POST', { ref, sha: target });
      } catch (error) {
        const actual = readTag()?.sha;
        keepUpload = actual !== before?.sha;
        if (actual !== target) throw error;
        console.warn('GitHub confirmed the new tag after the update request failed.');
      }
    }
    // Leave the existing title, notes and other downloads alone.
    request(endpoint, 'PATCH', { target_commitish: 'main', draft: false, prerelease: false, make_latest: 'true' });
    const latest = request('releases/latest');
    if (latest.id !== release.id || latest.tag_name !== tag || readTag()?.sha !== target ||
        current(latest)?.id !== staged.id || current(latest).digest !== digest)
      throw new Error('Could not verify the latest release, tag and ZIP. Check GitHub before retrying.');
    if (previous) request(asset(previous.id), 'DELETE');
    return latest.html_url;
  } catch (error) {
    if (keepUpload) {
      throw new Error(`${error.message}\nThe tag may already have moved. Check ${tag} and ${zip} on GitHub` +
        (previous ? ` before removing ${backup}.` : '.'));
    }
    // A timed-out rename may have succeeded. Check IDs before reverting anything.
    try {
      const live = request(endpoint);
      const pending = live.assets.find(a => staged ? a.id === staged.id : a.name === pendingName);
      if (pending?.name === zip) rename(pending.id, pendingName);
      if (previous && live.assets.some(a => a.id === previous.id && a.name === backup)) rename(previous.id, zip);
      if (pending && (pending.name === pendingName || pending.name === zip)) request(asset(pending.id), 'DELETE');
    } catch (cleanup) {
      throw new Error(`${error.message}\nCheck ${pendingName} and ${backup} on GitHub: ${cleanup.message}`);
    }
    throw error;
  }
}

async function main() {
  const [head, file] = process.argv.slice(2);
  if (!/^[a-f0-9]{40}$/.test(head) || !file || !/^BFBC2-Remastered-[a-f0-9]{32}\.zip$/.test(path.basename(file)))
    throw new Error('Run Make-Release.bat to package and publish.');
  const digest = 'sha256:' + await sha256File(file);
  const url = publish(head, path.basename(file), digest, api, () => {
    console.log(`  Uploading the verified ZIP to ${repo}...`);
    gh(['release', 'upload', tag, file, '--repo', `github.com/${repo}`]);
  });
  console.log(`  Published ${url}`);
}

if (require.main === module) main().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
module.exports = { publish };
