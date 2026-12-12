# TernCue · Field notes for the first eight weeks

Private working drafts. Nothing here has been sent. Use only after checking the
[public repository](https://github.com/wankun10086/terncue), the Windows download
and the steps on a clean machine. The actual maker should adapt the wording and
disclose their role. Use original or licensed example subtitles throughout.

## Community post for a forum that allows maker submissions

**How do you check an SRT translation before publishing a lesson?**

I’m building TernCue at Reedbench for people who already have an SRT file.
It’s a free, MIT-licensed Windows x64 app. You choose a translation provider
and use your own API key. The app sends subtitle text to that provider and
keeps the timecodes from your file. Your provider may charge for translation.

I’d like to learn what happens when you correct the source after reviewing a
translation. On your last project, how did you decide which lines to check again?

The [code and Windows release](https://github.com/wankun10086/terncue) are here.
Please leave out client text, project names and API keys.

## Reply to someone who has already volunteered

Thanks for offering to try TernCue. Could we spend 15 minutes on how you handle
subtitle revisions? I can provide a short example SRT. We can also do this in
writing. Please keep your screen private when entering a key. If you prefer
to skip the API call, we can just talk through your usual workflow.

## Interview guide · 15 minutes

| Time | Ask or observe |
| --- | --- |
| 0–1 min | “May I take anonymous notes on the steps, rough time and problems? No recording. You can skip any step or stop at any time.” If declined, take no notes. |
| 1–4 min | “Walk me through the last subtitle file you delivered. Which tools did you use? What did they cost? What happened the last time the source changed after review?” Ask for an actual example without requesting the file. |
| 4–9 min | “Here’s a short sample SRT. How would you get a translated copy ready for upload?” Let the person navigate unaided. Before any API call, explain the destination and possible charge. Ask permission. Check the exported file together. Note help needed, errors and any change to timings. |
| 9–12 min | “Suppose two lines changed and a third line had been hand-edited. Show me how you’d update the translation today. What would you distrust about an automatic update?” Record the existing workaround and minutes of rework. |
| 12–15 min | “We’re considering an optional Pro edition that retranslates changes while preserving human edits. It would cost USD 19 once, with provider charges separate. What would you do for your next project at that price? What might stop you?” If they identify a project, ask whether they would buy when available. Explain there’s no order or charge today. |

**One week later, only with permission** — “Have you used the tool on another
file? Where did you switch back to your old workflow?” Record the outcome
without collecting contact details in the research sheet.

## Eight topics, one per week

| Week | Topic | Evidence to prepare | Suggested channel |
| --- | --- | --- | --- |
| 1 | What stays unchanged when an SRT is translated? | A short original SRT and a timestamp comparison | GitHub README |
| 2 | One lesson, one translated track | A Windows x64 screen recording with no visible keys | Tutorial video |
| 3 | Where subtitle text goes | A local vs. provider data-flow diagram and a cost caveat | English and Chinese site guide |
| 4 | What does YouTube accept? | A plain UTF-8 SRT with no styling and the [format rules](https://support.google.com/youtube/answer/2734698?hl=en) | Creator forum if allowed |
| 5 | What happens when a provider rejects a request? | A clearly labelled simulated failure and recovery steps | GitHub troubleshooting guide |
| 6 | Which lines do editors review twice? | A synthetic before-and-after lesson with two corrections | Opt-in interviews |
| 7 | What if a corrected line already has a human translation? | A revision prototype labelled as a concept until shipped | Private user test if demand is confirmed |
| 8 | Can a reviewer recognize every changed line? | A reproducible test, observed limitations and next step | Project update on the site |

**Channel checks.** Read the specific community rules on posting day. On
[Reddit](https://support.reddithelp.com/hc/en-us/articles/360043504051-Spam),
omit links when required, skip communities that bar self-promotion or generated
text, and avoid repeated cross-posting, unsolicited messages and vote requests.
On [Hacker News](https://news.ycombinator.com/newsguidelines.html), the maker
must write their own submission and comments from scratch without AI editing.
Do not post any draft from this file there. Consider [Show HN](https://news.ycombinator.com/showhn.html)
only for substantial, personally built work people can try directly. Bring a
working download, sample and genuine technical choices to discuss. Skip a
landing page, a waitlist or a minor version announcement.
