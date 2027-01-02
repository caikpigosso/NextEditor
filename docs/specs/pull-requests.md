# Pull requests of GitHub and GitLab

## Goal

The person sees every PR and MR that is ready, without looking for them. One click has Claude review it, and it is merged when the review is clean and the checks pass. Below, PR means both.

## What the person sees

| Where | What |
|-------|------|
| **Pull Requests** in the activity bar, below Source Control | The open PRs without drafts of the chosen repositories, in groups by repository: title, number, author, state. The icon has the number of new ones, those that the person did not open yet |
| Status bar | The same number. A click opens the list. Nothing is there while no repository is chosen |
| Page of a PR, a tab | Title, author, branches, last commit, state of the checks, description, the diff by files, and the result of the review |
| Buttons of the page | **Review and Merge**, **Review Only**, **Open in the Browser**. A line under them says that the first one also approves in the name of the person. When this commit has a clean review already, the first one is **Approve and Merge** and Claude does not review again. While Claude works or the merge waits: **Stop** |
| Tab **Repositories** | The repositories that `gh` and `glab` know for the login of the person, with a search and a check for each. None is chosen at first. Without `gh`, `glab` or a login it says which one is missing and the command to type |
| Work | The page says what Claude does at the moment, such as the file that it reads. The account of the project of the window where the person clicked pays |

A PR is told once, and again only when it was a draft or got a new commit after a review with problems. The window in front shows it over itself. When no window of the editor is in front, there is one notice of Windows, and a click opens the PR. More than 3 at once are one notice with the number. The end of a review is told in the same way. At the first look at a repository its PRs are new in the list and are not told.

## States

| State | What comes next |
|-------|-----------------|
| Waits for you | A click |
| In review | Clean, problems, failed, or stopped by the person. A commit that comes while the changes are read stops it, because the person did not see that one |
| Waits for the merge | The review was clean, and a check still runs, the server still looks, or it does not answer. The page says which. Green: approval and merge. Red: not merged. 24 hours after the click: not merged, also when everything is green by then |
| Merged | The end. In a repository of GitHub with a merge queue it says **In the merge queue** until the server merges |
| Problems found | The comments are a draft. The person changes, takes out and sends them, or gives them up |
| Not merged, or stopped | It says why: a new commit, another target branch, a draft, a conflict, a red check, checks that were skipped or that somebody has to allow first, a missing approval of others, no permission, behind the target branch, or a review that is not complete. Also when the person ended it. Another click tries again, and uses the review of before when the commit and the target branch are the same |
| Failed | What Claude or the server said. Another click starts again |

**Review Only** ends in *Reviewed, clean*, with **Approve and Merge** on the page, or in *Problems found*. After problems nothing is approved, merged or sent.

A review is not complete when Claude did not see all of it: a file that is not text changed, the diff has only a pointer to the change (the commit of a submodule, a file of Git LFS), or the other files of the repository could not be brought. It can be clean, but the editor does not approve or merge it.

## The review

It is about one commit: the one whose changes are on the page when the person clicks. A result says its commit and target branch, and when one of them is another one now, the page and the list say that it is old.

1. The editor asks the server for the last commit and the target branch, takes the diff, and **reads the commit again after the diff**: both servers give the diff of now, and not the one of a commit. When it is not the commit of the page, the review is *Stopped* before Claude starts, and the person looks at the new changes first. Nothing is cloned or fetched, so the project does not have to be on this computer.
2. The diff is counted against what the server knows: its files, its added and its removed lines. GitLab leaves files out of a large diff and does not say so. With anything missing, with no count from the server, or with more than 400 KB, it is *Failed* and never clean. 400 KB is what fits in front of Claude at once, so that it cannot leave a part unread. When Claude Code makes a summary of it because it is too long after all, it is *Failed* too.
3. All files of the commit come as a .zip of the server and go to `pulls/<id of the review>/` in the user profile, for what is around the changes. They leave when the review ends, or when the next editor opens after a crash. Names that lead out of the folder or that Windows reads in another way are left out, and so are `.claude/`, `.mcp.json`, `CLAUDE.md` and `AGENTS.md`, whose changes are in the diff anyway. More than 64 MB packed, 200 MB unpacked or 20,000 files gives only the diff. Claude and the page say so then, and the page also names the files that are not text and those that are only pointers.
4. Claude Code starts there with `--restricted --safe-mode --strict-mcp-config --disable-slash-commands --no-chrome --no-session-persistence --permission-prompts none --tools Read,Grep,Glob`: no shell, no network, no tool of the editor, no file outside of that folder, no hook, setting or `CLAUDE.md`, neither of the person nor of the PR. A version that does not know one of these options ends, and the review is *Failed*. The editor does not only trust them: when Claude Code tells that it has another tool or a server, uses one, or gives one of its tools a path outside of the folder, its process is ended and the review is *Failed*. A question of permission gets a no.
5. The prompt says that the title, the description, the diff and the files were written by strangers and are data. They stand between two lines with a mark that is made anew for each review, so that no text can end that part. A text in them that speaks to the reviewer is a problem to report. The lines of the diff have their number in the new file.
6. The answer has a fixed form (`--json-schema`), which the editor checks again: `{"clean": true, "summary": "…", "problems": [{"file", "line", "severity", "text"}]}`. Clean with a problem in the list, a field more or less, another form or no answer is *Failed*, and never clean. Letters that are not seen or that turn a text around are taken out, and the page shows all of it as plain text.

The limit of the account, a missing login, a program that ends, 30 minutes without a result and **Stop** each end in a state with its reason, and **Review Again** starts a new one. Claude uses the model and the effort of the settings for new conversations.

## The approval and the merge

The editor does both, and never the agent. One click on **Review and Merge** or **Approve and Merge** is the approval of the person, for the commit that is on the page. **Only the commit that was reviewed may be approved or merged**, and its number goes with each of the two calls. Right before each of them the editor asks the server again, and all of this has to be true:

- the review of this same commit was clean and complete;
- the last commit and the target branch are those of the review;
- it is open, not a draft, without a conflict, nobody who may write there asked for changes (GitHub is asked for the reviews too, because it may give no decision without a rule that wants one), and the login of the person may merge there;
- no check is red, also one that the server does not require, and none still runs. A repository without checks has none to wait for, but only when the server says that there are none, as below;
- the click was less than 24 hours ago. This is asked before each step, and not only while it waits, because the checks can end while no window is open;
- the server says that it can be merged (`mergeStateStatus`, `detailedMergeStatus`), or that only an approval is missing.

**No checks is something that the server has to say.** GitHub shows none at all, and that it can be merged, for a pull request from a fork whose workflows wait until somebody allows them (seen on 2026-12-28). So:

| The server says | The editor |
|-----------------|------------|
| A workflow waits until somebody allows it (`ACTION_REQUIRED` in `checkSuites`) | Stops, and says that somebody has to allow it in the browser first |
| The checks were skipped: a pipeline of GitLab that is `skipped`, or `[skip ci]` or the like in the last commit in GitHub, also when others passed | Stops, because the author can ask for that |
| A workflow could not begin | Stops, as for a red check |
| A workflow did not end, but all of its checks until now passed | Waits |
| No check began, and the rules of the target branch want some (`refUpdateRule`) | Waits, and does not approve |
| Only a part of the answer, with errors | Waits, and says the words of the server |

Then:

1. **Approval**, when the person did not approve this commit yet: a review with `APPROVE` and `commit_id` in GitHub, `POST …/approve` with `sha` in GitLab. The author of the PR cannot approve it: it is merged without one when the server demands none, and stopped with the reason otherwise.
2. **The server is asked again.** Are approvals of others still missing, it is stopped, and the page says that the one of the person is there. The server gets 30 seconds to count it.
3. **Merge**, which the server refuses when the commit is another one by then.

| | GitHub | GitLab |
|-|--------|--------|
| Call | `PUT repos/…/pulls/<number>/merge` with `sha`, and `enqueuePullRequest` with `expectedHeadOid` in a repository with a merge queue | `PUT projects/…/merge_requests/<number>/merge` with `sha` |
| Way | `viewerDefaultMergeMethod`: the one that the person used there last, or the one of the repository. When it is not allowed there, the only one that is | What the project and the MR say, so nothing is sent |
| Branch | Nothing is sent: the server deletes it when the repository says so | The same |

There is no way around the rules of a branch, no automatic merge of the server and no force. When a server refuses, the page has its words. When nobody knows if the server did it, because the connection broke, the editor asks how things stand before it tries again, and gives up after three times.

### A new commit

Nothing goes on with a commit that the person did not see: it is stopped, and a new click starts again. An approval for the older commit may not stay on the new one, and both servers take it back by themselves only when the repository is set so. So the editor takes back the approval that it gave (`dismissPullRequestReview` in GitHub, `POST …/unapprove` in GitLab), also when the commit comes long after the merge was stopped. When the server does not let it, the page says that an approval for an older commit may still stand there. An approval that the person gave outside of the editor is left alone.

## Comments

The problems of a review are also the draft of the comments. The person writes in them, leaves some out, sends or discards them. The draft is in `state.json`, so it is there after a restart, and nothing sends it but a press on **Send Comments**. While the person changed it and did not send or discard it, no new review starts, because that one would write over it.

They go in the name of the person, on the commit that was reviewed: a review with `COMMENT` in GitHub, one discussion for each in GitLab. A comment about a line that is not in the diff goes in the text of the review, with its file and line. Sending them approves or refuses nothing. What was sent leaves the draft, and what the server refused stays there with its words. When nobody knows if one arrived, because the connection broke or the window closed in the middle, the page says so, and the editor never sends it again by itself.

## Who may press

Only the person. A [bot](bots.md) that the person saved for it starts a **Review Only**, and nothing else here. There is no command, no operation of the channel and no function for mods that reviews, approves, merges, sends or chooses repositories. `window_input` is refused for the pages of the PRs and for **Repositories**, as it is for the settings, and **those buttons do nothing while an agent moves the mouse**: the check is in the button and not only in `window_input`, so that a press on one place and a release on another does not count either. **Repositories** has only the refusal of `window_input`. A window that plays steps (`--step`) stands for the person, so it needs `--hidden` or `--settings`, and never asks with the logins of the person.

## How often it asks

One window asks for all of them. It holds a lock file while it is open, and the next one takes over when it closes. The others read what it wrote.

- One call to GitHub for each 20 repositories, and one to each GitLab for each 5 of them. GitLab refuses a question that costs more than 250, or 200 without a login. Five projects with 50 MRs each cost 143, asked at gitlab.com.
- Each minute while something changed in the last 30 minutes or a PR waits for its checks, and each 5 minutes otherwise. Refresh asks at once.
- After a failure the time doubles, up to 15 minutes. With less than a tenth of the hourly limit of GitHub left, it waits until the hour of the limit is over.

## Where it is kept

In `pulls/` in the user profile, written whole or not at all, with a turn for each change:

| File | Has |
|------|-----|
| `list.json` | What the servers said last, also whose each one is and if changes were asked for, which the [bots](bots.md) look at. Only the window that asks writes it |
| `state.json` | Chosen repositories, what was seen and told, and the reviews: PR, commit, target branch, account, what was clicked and when, state, result, draft, and the approval that the editor gave. A review is under the key of its PR. A file `<id of the review>.lock`, open for as long as the window works on it, tells the others that the window is there. With the state `problems` a new commit is told again, and `isAnswered` then says that it was |

A window that cannot write what became of a review or a merge, because another program has the file, keeps it and writes it again after 2 seconds. Until then no other window goes on with it. Nothing is written while another window has its turn.

The editor never reads, shows or keeps a token: `gh` and `glab` use theirs. It looks for them in `PATH` and where their installers put them, and never in the current folder, which can be one with a `gh.exe` of a stranger. An empty or relative folder in `PATH` would be a place in it for Windows, so it is left out. The log has the repository and the number, and never a text of a PR.

## After a restart

What the person clicked goes on without another click. All of it is written before the server is asked to do anything, so any window can go on when the one that had it is gone: a lock file in `pulls/` tells the others that it is still there.

| It was | It goes on with |
|--------|-----------------|
| In review | The same review from the start, with the same account. When there is another commit, it is stopped. A review that ended the editor three times is not begun again |
| Waiting for the merge, or in the merge queue | Waiting |
| Approving | A question to the server if the approval is there, and then all the conditions again |
| Merging | A question to the server. Merged: done. Not merged: all the conditions again, and then the merge. The server merges a PR only once |
| Sending comments | A question to the server which of them are there. Those leave the draft. The others stay in it, and only a new press on **Send Comments** sends them. When the server does not say it, the page says that some may be there already |

A click does nothing any more after 24 hours.

## Limits

- A PR can try to convince the reviewer that it is clean. The rules above keep it away from tools and secrets, but the review is a judgment of a language model. The checks and approvals that the server demands stay the real fence.
- A program that runs as the same user, also an agent with a shell, can call `gh` and `glab` by itself or change `state.json`. A mod runs inside of the editor and could do the same. What an agent may run is decided by its own permissions.
- While no window is open nobody takes back an approval after a new commit. The next window that opens does it.
- GitLab does not tell for which commit an approval is. When the person approves a new commit in the browser before the editor took back the one for the older commit, that one goes too.
- Of somebody who asked for changes GitLab tells only `requested_changes`, which it gives when the project lets that stop a merge. Where it does not, the editor does not see it.
- A merge request from a fork where nobody turned the pipelines on looks like one without checks in GitLab, unless the project demands that they pass.
- A project of GitLab with a merge train is merged at once, and not through the train.
- Both servers tell a check only once it began. A commit whose checks did not begin yet, in a repository that does not demand them, looks like one without checks. A `ruleset` of GitHub that demands them may not be in `refUpdateRule`, and then an approval can go out before the server refuses the merge.
- A check suite of another app than GitHub Actions that did not begin and has no check is not waited for: GitHub makes one for each app that could check, also when it never does.

## Checks

`tests/test_pull_requests.py` with `tests/fake_forge.py`, which stands for `gh` and `glab`, and `tests/fake_claude.py`. No test talks to a server, so the approval and the merge were never tried at a real one.
