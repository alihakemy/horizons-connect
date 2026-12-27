// Draws the app icon: swift assets/icon.swift <out dir>
import AppKit
let out=CommandLine.arguments[1]
func draw(_ n:Int)->Data{let r=NSBitmapImageRep(bitmapDataPlanes:nil,pixelsWide:n,pixelsHigh:n,bitsPerSample:8,samplesPerPixel:4,hasAlpha:true,isPlanar:false,colorSpaceName:.deviceRGB,bytesPerRow:0,bitsPerPixel:0)!
 NSGraphicsContext.saveGraphicsState();NSGraphicsContext.current=NSGraphicsContext(bitmapImageRep:r);let t=NSAffineTransform();t.scale(by:CGFloat(n)/1024);t.concat()
 let bg=NSBezierPath(roundedRect:NSRect(x:88,y:88,width:848,height:848),xRadius:190,yRadius:190);NSGradient(starting:NSColor(red:0.05,green:0.10,blue:0.30,alpha:1),ending:NSColor(red:0.98,green:0.55,blue:0.30,alpha:1))!.draw(in:bg,angle:-90)
 NSColor.white.setStroke();for x in [190,554]{let s=NSBezierPath(roundedRect:NSRect(x:x,y:440,width:280,height:210),xRadius:30,yRadius:30);s.lineWidth=34;s.stroke()}
 let l=NSBezierPath();l.lineWidth=34;l.lineCapStyle = .round;l.move(to:NSPoint(x:330,y:432));l.line(to:NSPoint(x:330,y:330));l.line(to:NSPoint(x:694,y:330));l.line(to:NSPoint(x:694,y:432));l.lineJoinStyle = .round;l.stroke()
 NSGraphicsContext.restoreGraphicsState();return r.representation(using:.png,properties:[:])!}
let set=out+"/AppIcon.iconset";try! FileManager.default.createDirectory(atPath:set,withIntermediateDirectories:true)
for s in [16,32,128,256,512]{try! draw(s).write(to:URL(fileURLWithPath:"\(set)/icon_\(s)x\(s).png"));try! draw(s*2).write(to:URL(fileURLWithPath:"\(set)/icon_\(s)x\(s)@2x.png"))}
let sizes=[16,32,48,256];let png=sizes.map(draw);var d=Data([0,0,1,0,UInt8(sizes.count),0]);var at=6+16*sizes.count
func le(_ v:Int,_ n:Int)->[UInt8]{(0..<n).map{UInt8(v>>(8*$0)&255)}}
for(i,s)in sizes.enumerated(){d+=[UInt8(s&255),UInt8(s&255),0,0,1,0,32,0]+le(png[i].count,4)+le(at,4);at+=png[i].count}
for p in png{d+=p};try! d.write(to:URL(fileURLWithPath:out+"/app.ico"))
